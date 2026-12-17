#include "LiveLinkMeshPayload.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace
{
    using namespace Ailu::LiveLinkMesh;
    using Bytes = std::vector<unsigned char>;
    constexpr char kGuid[] = "01234567-89ab-cdef-0123-456789abcdef";
    constexpr std::uint64_t kRevision = 0x0102030405060708ull;
    constexpr size_t kHeaderSize = 76u;
    constexpr size_t kVertexCount = 4u;
    constexpr size_t kFirstSubmesh = kHeaderSize + kVertexCount * 48u;
    std::uint32_t s_checks = 0u;
    std::uint32_t s_failures = 0u;

    void Check(bool condition, const char *name)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::printf("FAIL %s\n", name);
        }
    }

    void AppendU32(Bytes &bytes, std::uint32_t value)
    {
        for (unsigned int shift = 0u; shift < 32u; shift += 8u)
            bytes.push_back(static_cast<unsigned char>(value >> shift));
    }

    void AppendU64(Bytes &bytes, std::uint64_t value)
    {
        AppendU32(bytes, static_cast<std::uint32_t>(value));
        AppendU32(bytes, static_cast<std::uint32_t>(value >> 32u));
    }

    void AppendFloat(Bytes &bytes, float value)
    {
        AppendU32(bytes, std::bit_cast<std::uint32_t>(value));
    }

    void SetU32(Bytes &bytes, size_t offset, std::uint32_t value)
    {
        for (unsigned int shift = 0u; shift < 32u; shift += 8u)
            bytes[offset++] = static_cast<unsigned char>(value >> shift);
    }

    std::uint32_t ReadU32(std::span<const unsigned char> bytes, size_t offset)
    {
        return static_cast<std::uint32_t>(bytes[offset]) |
               (static_cast<std::uint32_t>(bytes[offset + 1u]) << 8u) |
               (static_cast<std::uint32_t>(bytes[offset + 2u]) << 16u) |
               (static_cast<std::uint32_t>(bytes[offset + 3u]) << 24u);
    }

    // Independently assembled wire data. The four attribute streams are contiguous and submesh indices follow each header.
    Bytes MakePayload()
    {
        Bytes bytes(kGuid, kGuid + 36u);
        AppendU64(bytes, kRevision);
        AppendU32(bytes, static_cast<std::uint32_t>(kVertexCount));
        AppendU32(bytes, 2u);
        for (float value : {-1.0f, -2.0f, -3.0f, 4.0f, 5.0f, 6.0f})
            AppendFloat(bytes, value);
        for (size_t vertex = 0u; vertex < kVertexCount; ++vertex)
            for (size_t axis = 0u; axis < 3u; ++axis)
                AppendFloat(bytes, static_cast<float>(vertex * 3u + axis) + 0.25f);
        for (size_t vertex = 0u; vertex < kVertexCount; ++vertex)
            for (float value : {0.0f, 1.0f, 0.0f})
                AppendFloat(bytes, value);
        for (size_t vertex = 0u; vertex < kVertexCount; ++vertex)
            for (float value : {1.0f, 0.0f, 0.0f, -1.0f})
                AppendFloat(bytes, value);
        for (size_t vertex = 0u; vertex < kVertexCount; ++vertex)
            for (float value : {0.25f, 0.75f})
                AppendFloat(bytes, value);
        AppendU32(bytes, 7u);
        AppendU32(bytes, 3u);
        for (std::uint32_t index : {0u, 2u, 1u})
            AppendU32(bytes, index);
        AppendU32(bytes, 42u);
        AppendU32(bytes, 3u);
        for (std::uint32_t index : {1u, 2u, 3u})
            AppendU32(bytes, index);
        return bytes;
    }

    bool SameView(const PayloadView &a, const PayloadView &b)
    {
        auto same_span = [](auto x, auto y) { return x.data() == y.data() && x.size() == y.size(); };
        if (a._guid.data() != b._guid.data() || a._guid.size() != b._guid.size() || a._revision != b._revision ||
            a._vertex_count != b._vertex_count || a._bounds != b._bounds || !same_span(a._positions, b._positions) ||
            !same_span(a._normals, b._normals) || !same_span(a._tangents, b._tangents) || !same_span(a._uvs, b._uvs) ||
            a._submeshes.size() != b._submeshes.size())
            return false;
        for (size_t index = 0u; index < a._submeshes.size(); ++index)
            if (a._submeshes[index]._material_slot != b._submeshes[index]._material_slot ||
                !same_span(a._submeshes[index]._indices, b._submeshes[index]._indices))
                return false;
        return true;
    }

    void CheckRejected(std::span<const unsigned char> bytes, bool strict, const PayloadView &sentinel)
    {
        auto output = sentinel;
        const bool accepted = DecodePayload(bytes, output, strict);
        Check(!accepted, "malformed payload rejected");
        Check(SameView(output, sentinel), "failure preserves output view");
    }

    void CheckProtocol()
    {
        const auto payload = MakePayload();
        Bytes unaligned{0xEEu};
        unaligned.insert(unaligned.end(), payload.begin(), payload.end());
        const auto bytes = std::span<const unsigned char>(unaligned).subspan(1u);
        PayloadView view;
        Check(DecodePayload(bytes, view), "valid unaligned payload accepted by default");
        Check(view._guid == kGuid && view._revision == kRevision && view._vertex_count == kVertexCount, "header fields decoded");
        Check(view._bounds == std::array<float, 6u>{-1.0f, -2.0f, -3.0f, 4.0f, 5.0f, 6.0f}, "bounds decoded");
        Check(view._positions.data() == bytes.data() + kHeaderSize && view._positions.size() == 48u &&
              view._normals.data() == bytes.data() + 124u && view._normals.size() == 48u &&
              view._tangents.data() == bytes.data() + 172u && view._tangents.size() == 64u &&
              view._uvs.data() == bytes.data() + 236u && view._uvs.size() == 32u, "attribute ranges borrow correct bytes");
        Check(view._submeshes.size() == 2u, "two submeshes decoded");
        if (view._submeshes.size() != 2u)
            return;
        Check(view._submeshes[0u]._material_slot == 7u && view._submeshes[0u]._indices.data() == bytes.data() + 276u &&
              view._submeshes[0u]._indices.size() == 12u && ReadU32(view._submeshes[0u]._indices, 4u) == 2u &&
              view._submeshes[1u]._material_slot == 42u && view._submeshes[1u]._indices.data() == bytes.data() + 296u &&
              view._submeshes[1u]._indices.size() == 12u && ReadU32(view._submeshes[1u]._indices, 8u) == 3u,
              "material slots and index ranges decoded");
        Check(ValidateData(view), "valid data passes standalone validation");
        PayloadView strict_view;
        Check(DecodePayload(bytes, strict_view, true) && SameView(view, strict_view), "strict decode matches default view");

        for (size_t length = 0u; length < bytes.size(); ++length)
            for (bool strict : {false, true})
                CheckRejected(bytes.first(length), strict, view);
        auto trailing = payload;
        trailing.push_back(0u);
        for (bool strict : {false, true})
            CheckRejected(trailing, strict, view);

        struct Mutation { size_t _offset; std::uint32_t _value; };
        const std::array mutations{
            Mutation{44u, 0u}, Mutation{44u, 16u * 1024u * 1024u + 1u}, Mutation{44u, 0xFFFFFFFFu},
            Mutation{48u, 0u}, Mutation{48u, 65536u}, Mutation{48u, 0xFFFFFFFFu},
            Mutation{kFirstSubmesh + 4u, 4u},
            Mutation{kFirstSubmesh + 4u, 15u}, Mutation{kFirstSubmesh + 4u, 0xFFFFFFFFu},
            Mutation{kFirstSubmesh + 24u, 4u}
        };
        for (const auto &mutation : mutations)
        {
            auto invalid = payload;
            SetU32(invalid, mutation._offset, mutation._value);
            for (bool strict : {false, true})
                CheckRejected(invalid, strict, view);
        }

        // Empty submeshes are valid protocol entries and retain their material slots.
        Bytes empty_submeshes(payload.begin(), payload.begin() + kFirstSubmesh);
        for (std::uint32_t slot : {7u, 42u})
        {
            AppendU32(empty_submeshes, slot);
            AppendU32(empty_submeshes, 0u);
        }
        for (bool strict : {false, true})
        {
            PayloadView empty_view;
            Check(DecodePayload(empty_submeshes, empty_view, strict), "empty index streams remain valid");
            Check(empty_view._submeshes.size() == 2u && empty_view._submeshes[0u]._material_slot == 7u &&
                  empty_view._submeshes[0u]._indices.empty() && empty_view._submeshes[1u]._material_slot == 42u &&
                  empty_view._submeshes[1u]._indices.empty(), "empty submesh slots preserved");
        }

        // Each submesh fits the individual cap, but their combined indices exceed it.
        Bytes excess(payload.begin(), payload.begin() + kFirstSubmesh);
        for (std::uint32_t slot : {1u, 2u})
        {
            AppendU32(excess, slot);
            AppendU32(excess, 9u);
            for (unsigned int index = 0u; index < 9u; ++index)
                AppendU32(excess, index % 4u);
        }
        for (bool strict : {false, true})
            CheckRejected(excess, strict, view);

        const std::array<size_t, 6u> data_offsets{52u, 76u, 124u, 172u, 236u, 276u};
        for (size_t offset : data_offsets)
        {
            for (std::uint32_t bad : {0x7F800000u, 0x7FC00000u})
            {
                auto invalid = payload;
                SetU32(invalid, offset, bad);
                PayloadView unchecked;
                Check(DecodePayload(invalid, unchecked), "default decode accepts unchecked values");
                Check(!ValidateData(unchecked), "standalone validation rejects invalid values");
                CheckRejected(invalid, true, view);
            }
        }
        for (std::uint32_t index : {4u, 0xFFFFFFFFu})
        {
            auto invalid = payload;
            SetU32(invalid, 276u, index);
            PayloadView unchecked;
            Check(DecodePayload(invalid, unchecked), "default decode accepts out-of-range index");
            Check(!ValidateData(unchecked), "strict validation rejects out-of-range index");
            CheckRejected(invalid, true, view);
        }
    }

    Bytes MakeWorkload()
    {
        constexpr std::uint32_t kCount = 4096u;
        Bytes bytes(kGuid, kGuid + 36u);
        AppendU64(bytes, kRevision);
        AppendU32(bytes, kCount);
        AppendU32(bytes, 1u);
        for (unsigned int i = 0u; i < 6u; ++i)
            AppendFloat(bytes, 1.0f);
        for (std::uint32_t i = 0u; i < kCount * 12u; ++i)
            AppendFloat(bytes, static_cast<float>(i % 13u) * 0.125f);
        AppendU32(bytes, 0u);
        AppendU32(bytes, kCount * 3u);
        for (std::uint32_t i = 0u; i < kCount * 3u; ++i)
            AppendU32(bytes, i % kCount);
        return bytes;
    }

    double TimeDecode(const Bytes &bytes, bool strict)
    {
        const auto start = std::chrono::steady_clock::now();
        for (unsigned int iteration = 0u; iteration < 16u; ++iteration)
        {
            PayloadView view;
            if (!DecodePayload(bytes, view, strict) || view._vertex_count != 4096u)
                ++s_failures;
        }
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
}

int main(int argc, char **argv)
{
    CheckProtocol();
    const auto workload = MakeWorkload();
    std::array<double, 5u> unchecked{}, strict{};
    for (size_t sample = 0u; sample < unchecked.size(); ++sample)
    {
        if (sample % 2u == 0u)
        {
            unchecked[sample] = TimeDecode(workload, false);
            strict[sample] = TimeDecode(workload, true);
        }
        else
        {
            strict[sample] = TimeDecode(workload, true);
            unchecked[sample] = TimeDecode(workload, false);
        }
    }
    std::sort(unchecked.begin(), unchecked.end());
    std::sort(strict.begin(), strict.end());
    std::printf("BlenderMeshPayloadSmoke checks=%u failures=%u unchecked_median_ms=%.3f strict_median_ms=%.3f\n",
                s_checks, s_failures, unchecked[2u], strict[2u]);
    if (argc > 1)
    {
        if (argc != 3 || std::string_view(argv[1]) != "--out")
            return 2;
        try
        {
            const std::filesystem::path directory(argv[2]);
            std::filesystem::create_directories(directory);
            std::ofstream output{directory / "blender-mesh-payload-smoke.json"};
            output << "{\"checks\":" << s_checks << ",\"failures\":" << s_failures
                   << ",\"iterations_per_sample\":16,\"samples\":5,\"unchecked_median_ms\":" << unchecked[2u]
                   << ",\"strict_median_ms\":" << strict[2u] << "}\n";
            if (!output)
                return 2;
        }
        catch (const std::filesystem::filesystem_error &)
        {
            return 2;
        }
    }
    return s_failures == 0u ? 0 : 1;
}

