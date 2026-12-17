#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <type_traits>
#include <utility>
#include <vector>

namespace Ailu::LiveLinkMesh
{
    struct SubmeshView
    {
        std::uint32_t _material_slot = 0u;
        std::span<const unsigned char> _indices;
    };

    struct PayloadView
    {
        std::string_view _guid;
        std::uint64_t _revision = 0u;
        std::uint32_t _vertex_count = 0u;
        std::array<float, 6u> _bounds{};
        std::span<const unsigned char> _positions, _normals, _tangents, _uvs;
        std::vector<SubmeshView> _submeshes;
    };

    template<typename T>
    inline bool ReadUnsigned(std::span<const unsigned char> bytes, size_t &offset, T &value)
    {
        static_assert(std::is_unsigned_v<T>);
        if (offset > bytes.size() || sizeof(T) > bytes.size() - offset)
            return false;
        if constexpr (std::endian::native == std::endian::little)
            std::memcpy(&value, bytes.data() + offset, sizeof(T));
        else
        {
            value = 0u;
            for (size_t byte = 0u; byte < sizeof(T); ++byte)
                value |= static_cast<T>(bytes[offset + byte]) << (byte * 8u);
        }
        offset += sizeof(T);
        return true;
    }

    inline bool ValidateData(const PayloadView &view)
    {
        for (const float value : view._bounds)
        {
            if (!std::isfinite(value))
                return false;
        }
        for (const auto bytes : {view._positions, view._normals, view._tangents, view._uvs})
        {
            size_t offset = 0u;
            while (offset < bytes.size())
            {
                std::uint32_t bits = 0u;
                if (!ReadUnsigned(bytes, offset, bits) || !std::isfinite(std::bit_cast<float>(bits)))
                    return false;
            }
        }
        for (const auto &submesh : view._submeshes)
        {
            size_t offset = 0u;
            while (offset < submesh._indices.size())
            {
                std::uint32_t index = 0u;
                if (!ReadUnsigned(submesh._indices, offset, index) || index >= view._vertex_count)
                    return false;
            }
        }
        return true;
    }

    // Only the scalar header is decoded. Attribute/index ranges borrow the command until ingestion completes.
    // Size/count checks are unconditional; optional value scans default off. Engine also guards indices before dereferencing positions.
    inline bool DecodePayload(std::span<const unsigned char> bytes, PayloadView &out_view, bool validate_data = false)
    {
        constexpr size_t kGuidBytes = 36u;
        constexpr size_t kHeaderBytes = 76u;
        if (bytes.size() < kHeaderBytes)
            return false;
        PayloadView view;
        view._guid = std::string_view(reinterpret_cast<const char *>(bytes.data()), kGuidBytes);
        size_t offset = kGuidBytes;
        std::uint32_t submesh_count = 0u;
        if (!ReadUnsigned(bytes, offset, view._revision) || !ReadUnsigned(bytes, offset, view._vertex_count)
            || !ReadUnsigned(bytes, offset, submesh_count) || view._vertex_count == 0u || view._vertex_count > 16u * 1024u * 1024u
            || submesh_count == 0u || submesh_count > 65535u)
            return false;
        for (float &value : view._bounds)
        {
            std::uint32_t bits = 0u;
            if (!ReadUnsigned(bytes, offset, bits))
                return false;
            value = std::bit_cast<float>(bits);
        }
        const std::uint64_t attribute_bytes = static_cast<std::uint64_t>(view._vertex_count) * 48u;
        if (attribute_bytes > bytes.size() - offset)
            return false;
        const auto take_stream = [&](size_t stride)
        {
            const size_t size = static_cast<size_t>(view._vertex_count) * stride;
            const auto stream = bytes.subspan(offset, size);
            offset += size;
            return stream;
        };
        view._positions = take_stream(12u);
        view._normals = take_stream(12u);
        view._tangents = take_stream(16u);
        view._uvs = take_stream(8u);
        if (submesh_count > (bytes.size() - offset) / 8u)
            return false;
        view._submeshes.reserve(submesh_count);
        std::uint64_t total_indices = 0u;
        for (std::uint32_t submesh = 0u; submesh < submesh_count; ++submesh)
        {
            std::uint32_t slot = 0u, count = 0u;
            if (!ReadUnsigned(bytes, offset, slot) || !ReadUnsigned(bytes, offset, count) || count % 3u != 0u
                || count > static_cast<std::uint64_t>(view._vertex_count) * 3u || count > (bytes.size() - offset) / 4u)
                return false;
            total_indices += count;
            if (total_indices > static_cast<std::uint64_t>(view._vertex_count) * 3u)
                return false;
            const size_t size = static_cast<size_t>(count) * 4u;
            view._submeshes.push_back({slot, bytes.subspan(offset, size)});
            offset += size;
        }
        if (offset != bytes.size() || (validate_data && !ValidateData(view)))
            return false;
        out_view = std::move(view);
        return true;
    }
}
