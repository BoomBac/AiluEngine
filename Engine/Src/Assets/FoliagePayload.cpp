#include "pch.h"
#include "Assets/FoliagePayload.h"
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>

namespace Ailu
{
    namespace
    {
        constexpr u64 kFnvOffset = 1469598103934665603ull;
        constexpr u64 kFnvPrime = 1099511628211ull;
        constexpr u32 kMaxPayloadLayers = 256u;
        constexpr u32 kMaxPayloadInstances = 2000000u;
        constexpr u32 kMaxPayloadChunks = 2000000u;
        constexpr size_t kPayloadHeaderSize = 4u + 2u + 2u + 4u + 4u + 4u + 8u + 4u;

        bool Fail(String *error, const char *message)
        {
            if (error)
                *error = message;
            return false;
        }

        void HashBytes(u64 &hash, const u8 *bytes, size_t size)
        {
            for (size_t index = 0u; index < size; ++index)
            {
                hash ^= bytes[index];
                hash *= kFnvPrime;
            }
        }

        void WriteU8(Vector<u8> &out, u8 value)
        {
            out.push_back(value);
        }

        void WriteU16(Vector<u8> &out, u16 value)
        {
            out.push_back(static_cast<u8>(value & 0xffu));
            out.push_back(static_cast<u8>((value >> 8u) & 0xffu));
        }

        void WriteU32(Vector<u8> &out, u32 value)
        {
            for (u32 shift = 0u; shift < 32u; shift += 8u)
                out.push_back(static_cast<u8>((value >> shift) & 0xffu));
        }

        void WriteI32(Vector<u8> &out, i32 value)
        {
            WriteU32(out, static_cast<u32>(value));
        }

        void WriteU64(Vector<u8> &out, u64 value)
        {
            for (u32 shift = 0u; shift < 64u; shift += 8u)
                out.push_back(static_cast<u8>((value >> shift) & 0xffu));
        }

        void WriteF32(Vector<u8> &out, f32 value)
        {
            WriteU32(out, std::bit_cast<u32>(value));
        }

        void WriteString(Vector<u8> &out, const String &value)
        {
            const size_t length = std::min<size_t>(value.size(), 0xffffu);
            WriteU16(out, static_cast<u16>(length));
            for (size_t index = 0u; index < length; ++index)
                out.push_back(static_cast<u8>(value[index]));
        }

        struct Reader
        {
            std::span<const u8> _bytes;
            size_t _offset = 0u;

            bool ReadU8(u8 &value)
            {
                if (_offset + 1u > _bytes.size())
                    return false;
                value = _bytes[_offset++];
                return true;
            }

            bool ReadU16(u16 &value)
            {
                if (_offset + 2u > _bytes.size())
                    return false;
                value = static_cast<u16>(_bytes[_offset]) | static_cast<u16>(static_cast<u16>(_bytes[_offset + 1u]) << 8u);
                _offset += 2u;
                return true;
            }

            bool ReadU32(u32 &value)
            {
                if (_offset + 4u > _bytes.size())
                    return false;
                value = static_cast<u32>(_bytes[_offset]) | (static_cast<u32>(_bytes[_offset + 1u]) << 8u) |
                    (static_cast<u32>(_bytes[_offset + 2u]) << 16u) | (static_cast<u32>(_bytes[_offset + 3u]) << 24u);
                _offset += 4u;
                return true;
            }

            bool ReadI32(i32 &value)
            {
                u32 raw = 0u;
                if (!ReadU32(raw))
                    return false;
                value = static_cast<i32>(raw);
                return true;
            }

            bool ReadU64(u64 &value)
            {
                value = 0u;
                for (u32 shift = 0u; shift < 64u; shift += 8u)
                {
                    u8 byte = 0u;
                    if (!ReadU8(byte))
                        return false;
                    value |= static_cast<u64>(byte) << shift;
                }
                return true;
            }

            bool ReadF32(f32 &value)
            {
                u32 raw = 0u;
                if (!ReadU32(raw))
                    return false;
                value = std::bit_cast<f32>(raw);
                return true;
            }

            bool ReadString(String &value)
            {
                u16 length = 0u;
                if (!ReadU16(length) || _offset + length > _bytes.size())
                    return false;
                value.assign(reinterpret_cast<const char *>(_bytes.data() + _offset), length);
                _offset += length;
                return true;
            }
        };

        bool Finite3(const Math::Vector3f &value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }
    }

    u64 FoliagePayloadHash(std::span<const u8> bytes)
    {
        u64 hash = kFnvOffset;
        HashBytes(hash, bytes.data(), bytes.size());
        return hash;
    }

    bool SerializeFoliagePayload(const ECS::FoliageComponent &component, Vector<u8> &out_bytes, u64 *out_hash, String *error)
    {
        if (component._layers.size() > kMaxPayloadLayers)
            return Fail(error, "Foliage payload layer count exceeds limit");
        if (component._instances.size() > kMaxPayloadInstances || component._chunks.size() > kMaxPayloadChunks)
            return Fail(error, "Foliage payload exceeds instance or chunk limit");
        if (!std::isfinite(component._chunk_size) || component._chunk_size <= 0.0f)
            return Fail(error, "Foliage payload chunk size must be finite and positive");
        for (const auto &chunk : component._chunks)
        {
            if (chunk._layer_index >= component._layers.size() || !Finite3(chunk._bounds_min) || !Finite3(chunk._bounds_max) ||
                static_cast<u64>(chunk._instance_offset) + chunk._instance_count > component._instances.size())
                return Fail(error, "Foliage payload chunk range or bounds are invalid");
        }
        for (const auto &instance : component._instances)
        {
            const Math::Vector3f position{instance._position.x, instance._position.y, instance._position.z};
            const Math::Vector3f scale{instance._scale.x, instance._scale.y, instance._scale.z};
            if (!Finite3(position) || !Finite3(scale))
                return Fail(error, "Foliage payload instance contains non-finite data");
        }
        Vector<u8> body;
        body.reserve(component._layers.size() * 64u + component._chunks.size() * 44u + component._instances.size() * 32u);
        WriteU32(body, static_cast<u32>(component._layers.size()));
        for (const auto &layer_source : component._layers)
        {
            ECS::FoliageLayerDesc layer = layer_source;
            ECS::NormalizeFoliageLayerLods(layer);
            if (layer._lods.size() > ECS::kMaxFoliageLodsPerLayer ||
                !std::isfinite(layer._cull_distance) || layer._cull_distance <= 0.0f ||
                !std::isfinite(layer._fade_range) || layer._fade_range < 0.0f ||
                !std::isfinite(layer._shadow_cull_distance) || layer._shadow_cull_distance < 0.0f)
                return Fail(error, "Foliage payload layer metadata is invalid");
            WriteString(body, layer._mesh.GetGuid().ToString());
            WriteString(body, layer._material.GetGuid().ToString());
            WriteU16(body, layer._submesh_index);
            WriteU8(body, layer._cast_shadow ? 1u : 0u);
            WriteF32(body, layer._cull_distance);
            WriteF32(body, layer._fade_range);
            WriteF32(body, layer._shadow_cull_distance);
            WriteU8(body, static_cast<u8>(layer._lods.size()));
            for (const auto &lod : layer._lods)
            {
                if (!std::isfinite(lod._screen_relative_transition) || lod._screen_relative_transition < 0.0f ||
                    !std::isfinite(lod._max_distance) || lod._max_distance < 0.0f)
                    return Fail(error, "Foliage payload LOD metadata is invalid");
                WriteString(body, lod._mesh.GetGuid().ToString());
                WriteString(body, lod._material.GetGuid().ToString());
                WriteU16(body, lod._submesh_index);
                WriteF32(body, lod._screen_relative_transition);
                WriteF32(body, lod._max_distance);
                WriteU8(body, lod._cast_shadow ? 1u : 0u);
            }
        }
        WriteU32(body, static_cast<u32>(component._chunks.size()));
        for (const auto &chunk : component._chunks)
        {
            WriteF32(body, chunk._bounds_min.x);
            WriteF32(body, chunk._bounds_min.y);
            WriteF32(body, chunk._bounds_min.z);
            WriteF32(body, chunk._bounds_max.x);
            WriteF32(body, chunk._bounds_max.y);
            WriteF32(body, chunk._bounds_max.z);
            WriteU32(body, chunk._layer_index);
            WriteU32(body, chunk._instance_offset);
            WriteU32(body, chunk._instance_count);
            WriteI32(body, chunk._cell_x);
            WriteI32(body, chunk._cell_z);
        }
        WriteU32(body, static_cast<u32>(component._instances.size()));
        for (const auto &instance : component._instances)
        {
            WriteF32(body, instance._position.x);
            WriteF32(body, instance._position.y);
            WriteF32(body, instance._position.z);
            WriteU32(body, instance._packed_rot_seed);
            WriteF32(body, instance._scale.x);
            WriteF32(body, instance._scale.y);
            WriteF32(body, instance._scale.z);
            WriteU32(body, instance._packed_tint);
        }
        const u64 hash = FoliagePayloadHash(body);
        out_bytes.clear();
        out_bytes.reserve(kPayloadHeaderSize + body.size());
        WriteU32(out_bytes, kFoliagePayloadMagic);
        WriteU16(out_bytes, kFoliagePayloadVersion);
        WriteU16(out_bytes, 0u);
        WriteU32(out_bytes, static_cast<u32>(component._layers.size()));
        WriteU32(out_bytes, static_cast<u32>(component._chunks.size()));
        WriteU32(out_bytes, static_cast<u32>(component._instances.size()));
        WriteU64(out_bytes, hash);
        WriteF32(out_bytes, component._chunk_size);
        out_bytes.insert(out_bytes.end(), body.begin(), body.end());
        if (out_hash)
            *out_hash = hash;
        return true;
    }

    namespace
    {
        bool DeserializeFoliagePayloadInternal(std::span<const u8> bytes, ECS::FoliageComponent &component, bool import_layers,
                                               bool import_layers_into_component, u32 expected_layer_count, String *error)
        {
            Reader reader{bytes};
            u32 magic = 0u, layer_count = 0u, chunk_count = 0u, instance_count = 0u;
            u16 version = 0u, reserved = 0u;
            u64 stored_hash = 0u;
            f32 chunk_size = 0.0f;
            if (!reader.ReadU32(magic) || !reader.ReadU16(version) || !reader.ReadU16(reserved) ||
                !reader.ReadU32(layer_count) || !reader.ReadU32(chunk_count) || !reader.ReadU32(instance_count) ||
                !reader.ReadU64(stored_hash) || !reader.ReadF32(chunk_size))
                return Fail(error, "Foliage payload header is truncated");
            if (magic != kFoliagePayloadMagic ||
                (version != kFoliagePayloadVersion && version != kFoliagePayloadLegacyVersion) || reserved != 0u)
                return Fail(error, "Foliage payload magic or version is invalid");
            if (layer_count > kMaxPayloadLayers || instance_count > kMaxPayloadInstances || chunk_count > kMaxPayloadChunks)
                return Fail(error, "Foliage payload header counts exceed limits");
            if (!std::isfinite(chunk_size) || chunk_size <= 0.0f)
                return Fail(error, "Foliage payload chunk size is invalid");
            if (expected_layer_count != 0xffffffffu && expected_layer_count != layer_count)
                return Fail(error, "Foliage payload layer count differs from the scene document");
            const size_t body_offset = reader._offset;
            u32 actual_layers = 0u, actual_chunks = 0u, actual_instances = 0u;
            if (!reader.ReadU32(actual_layers) || actual_layers != layer_count)
                return Fail(error, "Foliage payload layer section count differs");
            ECS::FoliageComponent candidate = component;
            if (import_layers_into_component)
            {
                candidate._layers.clear();
                candidate._chunks.clear();
                candidate._instances.clear();
            }
            candidate._chunk_size = chunk_size;
            if (import_layers_into_component)
                candidate._layers.reserve(layer_count);
            for (u32 index = 0u; index < layer_count; ++index)
            {
                ECS::FoliageLayerDesc layer{};
                String mesh_guid, material_guid;
                u16 submesh = 0u;
                u8 cast_shadow = 0u;
                if (!reader.ReadString(mesh_guid) || !reader.ReadString(material_guid) || !reader.ReadU16(submesh) ||
                    !reader.ReadU8(cast_shadow) || !reader.ReadF32(layer._cull_distance) || !reader.ReadF32(layer._fade_range) ||
                    !reader.ReadF32(layer._shadow_cull_distance))
                    return Fail(error, "Foliage payload layer section is truncated");
                if (!mesh_guid.empty() && !Guid(mesh_guid).IsValid())
                    return Fail(error, "Foliage payload layer mesh GUID is invalid");
                if (!material_guid.empty() && !Guid(material_guid).IsValid())
                    return Fail(error, "Foliage payload layer material GUID is invalid");
                if (!std::isfinite(layer._cull_distance) || layer._cull_distance <= 0.0f || !std::isfinite(layer._fade_range) ||
                    layer._fade_range < 0.0f || !std::isfinite(layer._shadow_cull_distance) || layer._shadow_cull_distance < 0.0f ||
                    cast_shadow > 1u)
                    return Fail(error, "Foliage payload layer metadata is invalid");
                if (import_layers_into_component && import_layers)
                {
                    if (!mesh_guid.empty())
                        layer._mesh.SetGuid(Guid(mesh_guid));
                    if (!material_guid.empty())
                        layer._material.SetGuid(Guid(material_guid));
                    layer._submesh_index = submesh;
                    layer._cast_shadow = cast_shadow != 0u;
                }
                if (version >= kFoliagePayloadVersion)
                {
                    u8 lod_count = 0u;
                    if (!reader.ReadU8(lod_count))
                        return Fail(error, "Foliage payload layer LOD count is truncated");
                    if (lod_count == 0u || lod_count > ECS::kMaxFoliageLodsPerLayer)
                        return Fail(error, "Foliage payload layer LOD count is invalid");
                    for (u8 lod_index = 0u; lod_index < lod_count; ++lod_index)
                    {
                        ECS::FoliageLodDesc lod{};
                        String lod_mesh_guid, lod_material_guid;
                        u16 lod_submesh = 0u;
                        u8 lod_cast_shadow = 0u;
                        if (!reader.ReadString(lod_mesh_guid) || !reader.ReadString(lod_material_guid) ||
                            !reader.ReadU16(lod_submesh) || !reader.ReadF32(lod._screen_relative_transition) ||
                            !reader.ReadF32(lod._max_distance) || !reader.ReadU8(lod_cast_shadow))
                            return Fail(error, "Foliage payload LOD section is truncated");
                        if (!lod_mesh_guid.empty() && !Guid(lod_mesh_guid).IsValid())
                            return Fail(error, "Foliage payload LOD mesh GUID is invalid");
                        if (!lod_material_guid.empty() && !Guid(lod_material_guid).IsValid())
                            return Fail(error, "Foliage payload LOD material GUID is invalid");
                        if (!std::isfinite(lod._screen_relative_transition) || lod._screen_relative_transition < 0.0f ||
                            !std::isfinite(lod._max_distance) || lod._max_distance < 0.0f || lod_cast_shadow > 1u)
                            return Fail(error, "Foliage payload LOD metadata is invalid");
                        if (import_layers_into_component && import_layers)
                        {
                            if (!lod_mesh_guid.empty())
                                lod._mesh.SetGuid(Guid(lod_mesh_guid));
                            if (!lod_material_guid.empty())
                                lod._material.SetGuid(Guid(lod_material_guid));
                            lod._submesh_index = lod_submesh;
                            lod._cast_shadow = lod_cast_shadow != 0u;
                            layer._lods.push_back(std::move(lod));
                        }
                    }
                }
                else if (import_layers_into_component && import_layers)
                {
                    ECS::NormalizeFoliageLayerLods(layer);
                }
                if (import_layers_into_component && import_layers)
                {
                    if (!layer._lods.empty())
                    {
                        layer._mesh = layer._lods.front()._mesh;
                        layer._material = layer._lods.front()._material;
                        layer._submesh_index = layer._lods.front()._submesh_index;
                    }
                    candidate._layers.push_back(std::move(layer));
                }
            }
            if (!reader.ReadU32(actual_chunks) || actual_chunks != chunk_count)
                return Fail(error, "Foliage payload chunk section count differs");
            candidate._chunks.reserve(chunk_count);
            for (u32 index = 0u; index < chunk_count; ++index)
            {
                ECS::FoliageChunkDesc chunk{};
                i32 cell_x = 0, cell_z = 0;
                if (!reader.ReadF32(chunk._bounds_min.x) || !reader.ReadF32(chunk._bounds_min.y) || !reader.ReadF32(chunk._bounds_min.z) ||
                    !reader.ReadF32(chunk._bounds_max.x) || !reader.ReadF32(chunk._bounds_max.y) || !reader.ReadF32(chunk._bounds_max.z) ||
                    !reader.ReadU32(chunk._layer_index) || !reader.ReadU32(chunk._instance_offset) || !reader.ReadU32(chunk._instance_count) ||
                    !reader.ReadI32(cell_x) || !reader.ReadI32(cell_z))
                    return Fail(error, "Foliage payload chunk section is truncated");
                if (chunk._layer_index >= layer_count || !Finite3(chunk._bounds_min) || !Finite3(chunk._bounds_max) ||
                    static_cast<u64>(chunk._instance_offset) + chunk._instance_count > instance_count)
                    return Fail(error, "Foliage payload chunk range or bounds are invalid");
                chunk._cell_x = cell_x;
                chunk._cell_z = cell_z;
                candidate._chunks.push_back(chunk);
            }
            if (!reader.ReadU32(actual_instances) || actual_instances != instance_count)
                return Fail(error, "Foliage payload instance section count differs");
            candidate._instances.reserve(instance_count);
            for (u32 index = 0u; index < instance_count; ++index)
            {
                Render::FoliageInstanceData instance{};
                if (!reader.ReadF32(instance._position.x) || !reader.ReadF32(instance._position.y) || !reader.ReadF32(instance._position.z) ||
                    !reader.ReadU32(instance._packed_rot_seed) || !reader.ReadF32(instance._scale.x) || !reader.ReadF32(instance._scale.y) ||
                    !reader.ReadF32(instance._scale.z) || !reader.ReadU32(instance._packed_tint))
                    return Fail(error, "Foliage payload instance section is truncated");
                if (!std::isfinite(instance._position.x) || !std::isfinite(instance._position.y) || !std::isfinite(instance._position.z) ||
                    !std::isfinite(instance._scale.x) || !std::isfinite(instance._scale.y) || !std::isfinite(instance._scale.z))
                    return Fail(error, "Foliage payload instance contains non-finite data");
                candidate._instances.push_back(instance);
            }
            if (reader._offset != bytes.size())
                return Fail(error, "Foliage payload has trailing bytes");
            const u64 computed_hash = FoliagePayloadHash(bytes.subspan(body_offset));
            if (computed_hash != stored_hash)
                return Fail(error, "Foliage payload content hash mismatch");
            if (import_layers_into_component)
            {
                candidate.MarkDirty();
                component = std::move(candidate);
            }
            else
            {
                component._chunks = std::move(candidate._chunks);
                component._instances = std::move(candidate._instances);
                component._chunk_size = candidate._chunk_size;
            }
            return true;
        }
    }

    bool DeserializeFoliagePayload(std::span<const u8> bytes, ECS::FoliageComponent &component, String *error)
    {
        return DeserializeFoliagePayloadInternal(bytes, component, true, true, 0xffffffffu, error);
    }

    bool ReadFoliagePayloadRuntimeData(std::span<const u8> bytes, u32 expected_layer_count,
                                       Vector<ECS::FoliageChunkDesc> &chunks, Vector<Render::FoliageInstanceData> &instances,
                                       f32 &chunk_size, String *error)
    {
        ECS::FoliageComponent temporary;
        if (!DeserializeFoliagePayloadInternal(bytes, temporary, false, true, expected_layer_count, error))
            return false;
        chunks = std::move(temporary._chunks);
        instances = std::move(temporary._instances);
        chunk_size = temporary._chunk_size;
        return true;
    }

    bool WriteFoliagePayloadFile(const Path &path, const ECS::FoliageComponent &component, u64 *out_hash, String *error)
    {
        Vector<u8> bytes;
        u64 hash = 0u;
        if (!SerializeFoliagePayload(component, bytes, &hash, error))
            return false;
        std::error_code fs_error;
        const Path parent = path.parent_path();
        if (!parent.empty())
            std::filesystem::create_directories(parent, fs_error);
        if (fs_error)
            return Fail(error, "Could not create Foliage payload directory");
        const Path temporary = path.wstring() + L".tmp";
        {
            std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
            if (!output || !output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
                return Fail(error, "Could not write Foliage payload file");
        }
        std::filesystem::rename(temporary, path, fs_error);
        if (fs_error)
        {
            std::filesystem::remove(temporary, fs_error);
            return Fail(error, "Could not commit Foliage payload file");
        }
        if (out_hash)
            *out_hash = hash;
        return true;
    }

    bool ReadFoliagePayloadFile(const Path &path, ECS::FoliageComponent &component, String *error)
    {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input)
            return Fail(error, "Could not open Foliage payload file");
        const std::streamoff size = input.tellg();
        if (size < static_cast<std::streamoff>(kPayloadHeaderSize) || size > 256ll * 1024ll * 1024ll)
            return Fail(error, "Foliage payload file size is invalid");
        Vector<u8> bytes(static_cast<size_t>(size));
        input.seekg(0);
        if (!input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
            return Fail(error, "Could not read Foliage payload file");
        return DeserializeFoliagePayload(bytes, component, error);
    }
}
