#pragma once

#include "Assets/AssetRegistry.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Interface/ImportSettings.h"
#include "Framework/Math/Vector.hpp"
#include <Windows.h>
#include <wincrypt.h>
#include <document.h>
#include <stringbuffer.h>
#include <writer.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <list>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Ailu::LiveLinkReuse
{
    using Math::Vector4f;

    inline constexpr std::array<const char *, 5u> kMaterialUVFields{
        "base_color_uv_transform", "normal_uv_transform", "roughness_uv_transform", "metallic_uv_transform", "emission_uv_transform"};

    inline bool ReadScalarTextureChannels(const rapidjson::Value &document, std::array<u32, 2u> &channels)
    {
        channels.fill(0u); // Legacy materials and packets sample Red.
        if (!document.IsObject())
            return false;
        constexpr std::array<const char *, 2u> kChannelFields{"roughness_channel", "metallic_channel"};
        for (size_t index = 0u; index < channels.size(); ++index)
        {
            const auto field = document.FindMember(kChannelFields[index]);
            if (field == document.MemberEnd())
                continue;
            if (!field->value.IsUint() || field->value.GetUint() > 4u)
                return false;
            channels[index] = field->value.GetUint();
        }
        return true;
    }

    inline bool ReadBaseColorMultiplyRoughnessR(const rapidjson::Value &document, bool &enabled)
    {
        enabled = false;
        if (!document.IsObject())
            return false;
        const auto field = document.FindMember("base_color_multiply_roughness_r");
        if (field == document.MemberEnd())
            return true;
        if (!field->value.IsBool())
            return false;
        enabled = field->value.GetBool();
        if (!enabled)
            return true;
        const auto roughness = document.FindMember("roughness_path");
        const auto color = document.FindMember("base_color_path");
        return roughness != document.MemberEnd() && roughness->value.IsString() && roughness->value.GetStringLength() != 0u
            && color != document.MemberEnd() && color->value.IsString() && color->value.GetStringLength() != 0u;
    }

    struct PreviewDustRecipe
    {
        bool _enabled = false;
        Vector4f _emission;
        Vector4f _fresnel_ramp;
        Vector4f _ramp_spatial;
        u32 _control_count = 0u;
        std::array<Vector4f, 6u> _control_rows;
    };

    inline bool ReadPreviewDustRecipe(const rapidjson::Value &document, PreviewDustRecipe &recipe)
    {
        recipe = {};
        if (!document.IsObject())
            return false;
        const auto field = document.FindMember("dust_recipe");
        if (field == document.MemberEnd())
            return true;
        const auto &source = field->value;
        if (!source.IsObject())
            return false;
        // This route is pure additive emission with no PBR texture slots or shadow-producing surface.
        for (const auto *name : {"base_color_path", "normal_path", "roughness_path", "metallic_path", "emission_path"})
        {
            const auto texture = document.FindMember(name);
            if (texture != document.MemberEnd() && (!texture->value.IsString() || texture->value.GetStringLength() != 0u))
                return false;
        }
        const auto schema = source.FindMember("schema");
        if (schema == source.MemberEnd() || !schema->value.IsUint() || schema->value.GetUint() != 1u)
            return false;
        const auto number = [](const rapidjson::Value &value, f32 &output)
        {
            if (!value.IsNumber())
                return false;
            const double scalar = value.GetDouble();
            if (!std::isfinite(scalar) || std::abs(scalar) > std::numeric_limits<f32>::max())
                return false;
            output = static_cast<f32>(scalar);
            return true;
        };
        const auto scalar = [&](const char *name, f32 &output)
        {
            const auto member = source.FindMember(name);
            return member != source.MemberEnd() && number(member->value, output);
        };
        const auto array = [&](const char *name, f32 *output, rapidjson::SizeType count)
        {
            const auto member = source.FindMember(name);
            if (member == source.MemberEnd() || !member->value.IsArray() || member->value.Size() != count)
                return false;
            for (rapidjson::SizeType index = 0u; index < count; ++index)
            {
                if (!number(member->value[index], output[index]))
                    return false;
            }
            return true;
        };
        if (!array("emission_rgb", recipe._emission.data, 3u) || !scalar("strength_scale", recipe._emission.w) ||
            !scalar("fresnel_ior", recipe._fresnel_ramp.x) || !scalar("fresnel_scale", recipe._fresnel_ramp.y) ||
            !array("ramp_positions", &recipe._fresnel_ramp.z, 2u) || !array("ramp_values", recipe._ramp_spatial.data, 2u) ||
            !scalar("spatial_gain", recipe._ramp_spatial.z) || !scalar("spatial_floor", recipe._ramp_spatial.w))
            return false;
        if (recipe._emission.x < 0.f || recipe._emission.y < 0.f || recipe._emission.z < 0.f || recipe._emission.w < 0.f ||
            recipe._fresnel_ramp.x <= 0.f || recipe._fresnel_ramp.y < 0.f || recipe._fresnel_ramp.z < 0.f ||
            recipe._fresnel_ramp.w > 1.f || recipe._fresnel_ramp.z >= recipe._fresnel_ramp.w ||
            recipe._ramp_spatial.x < 0.f || recipe._ramp_spatial.y < 0.f || recipe._ramp_spatial.z < 0.f || recipe._ramp_spatial.w < 0.f)
            return false;
        const auto controls = source.FindMember("control_rows");
        if (controls == source.MemberEnd() || !controls->value.IsArray() || (controls->value.Size() != 0u && controls->value.Size() != 2u))
            return false;
        recipe._control_count = controls->value.Size();
        for (rapidjson::SizeType control = 0u; control < recipe._control_count; ++control)
        {
            const auto &rows = controls->value[control];
            if (!rows.IsArray() || rows.Size() != 3u)
                return false;
            for (rapidjson::SizeType row = 0u; row < 3u; ++row)
            {
                if (!rows[row].IsArray() || rows[row].Size() != 4u)
                    return false;
                for (rapidjson::SizeType column = 0u; column < 4u; ++column)
                {
                    if (!number(rows[row][column], recipe._control_rows[control * 3u + row].data[column]))
                        return false;
                }
            }
        }
        recipe._enabled = true;
        return true;
    }

    inline bool ReadMaterialUVTransforms(const rapidjson::Value &document, std::array<Vector4f, 5u> &transforms)
    {
        if (!document.IsObject())
            return false;
        transforms.fill(Vector4f(1.0f, 1.0f, 0.0f, 0.0f));
        for (size_t slot = 0u; slot < transforms.size(); ++slot)
        {
            const auto field = document.FindMember(kMaterialUVFields[slot]);
            if (field == document.MemberEnd())
                continue;
            if (!field->value.IsArray() || field->value.Size() != 4u)
                return false;
            for (rapidjson::SizeType component = 0u; component < 4u; ++component)
            {
                if (!field->value[component].IsNumber())
                    return false;
                const double value = field->value[component].GetDouble();
                if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<f32>::max())
                    return false;
                transforms[slot].data[component] = static_cast<f32>(value);
            }
        }
        return true;
    }

    template<typename T>
    inline void AppendValue(String &output, const T &value)
    {
        output.append(reinterpret_cast<const char *>(&value), sizeof(value));
    }

    inline String TextureRecipe(const TextureImportSetting &settings)
    {
        String result("BlenderTexture/1;");
        AppendValue(result, settings._name_id.size());
        result.append(settings._name_id);
        AppendValue(result, settings._is_copy);
        AppendValue(result, settings._is_reimport);
        AppendValue(result, settings._content);
        AppendValue(result, settings._is_srgb);
        AppendValue(result, settings._generate_mipmap);
        AppendValue(result, settings._is_readable);
        AppendValue(result, settings._max_size);
        AppendValue(result, settings._compression);
        AppendValue(result, settings._compression_quality);
        const auto &sampler = settings._sampler_desc;
        AppendValue(result, sampler._filter);
        AppendValue(result, sampler._address_u);
        AppendValue(result, sampler._address_v);
        AppendValue(result, sampler._address_w);
        AppendValue(result, sampler._max_anisotropy);
        AppendValue(result, sampler._mip_bias);
        AppendValue(result, sampler._min_lod);
        AppendValue(result, sampler._max_lod);
        for (u32 index = 0u; index < 4u; ++index)
            AppendValue(result, sampler._border_color.data[index]);
        return result;
    }

    inline String TextureContentKey(String extension, const TextureImportSetting &settings, const String &hash, String role = "Texture")
    {
        for (char &character : extension)
        {
            if (character >= 'A' && character <= 'Z')
                character = static_cast<char>(character - 'A' + 'a');
        }
        role += "/2;";
        AppendValue(role, extension.size());
        role += extension;
        role += TextureRecipe(settings);
        role += hash;
        return role;
    }

    inline void WriteCanonical(const rapidjson::Value &value, rapidjson::Writer<rapidjson::StringBuffer> &writer, bool omit_transport)
    {
        if (value.IsObject())
        {
            std::vector<const rapidjson::Value::Member *> members;
            for (auto member = value.MemberBegin(); member != value.MemberEnd(); ++member)
            {
                const std::string_view name(member->name.GetString(), member->name.GetStringLength());
                if (omit_transport && (name == "revision" || name == "sequence" || name == "seq" || name == "run_id"))
                    continue;
                members.push_back(&*member);
            }
            std::stable_sort(members.begin(), members.end(), [](const auto *left, const auto *right)
            {
                return std::string_view(left->name.GetString(), left->name.GetStringLength())
                    < std::string_view(right->name.GetString(), right->name.GetStringLength());
            });
            writer.StartObject();
            for (const auto *member : members)
            {
                writer.Key(member->name.GetString(), member->name.GetStringLength());
                WriteCanonical(member->value, writer, false);
            }
            writer.EndObject();
        }
        else if (value.IsArray())
        {
            writer.StartArray();
            for (const auto &item : value.GetArray())
                WriteCanonical(item, writer, false);
            writer.EndArray();
        }
        else if (!value.Accept(writer))
            throw std::runtime_error("Live Link canonical JSON contains an unsupported value");
    }

    inline String CanonicalJson(const rapidjson::Value &value, bool omit_transport_fields = false)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        WriteCanonical(value, writer, omit_transport_fields);
        return {buffer.GetString(), buffer.GetSize()};
    }

    class DigestBuilder final
    {
    public:
        DigestBuilder()
        {
            if (!CryptAcquireContextW(&_provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)
                || !CryptCreateHash(_provider, CALG_SHA_256, 0u, 0u, &_hash))
            {
                if (_provider)
                    CryptReleaseContext(_provider, 0u);
                throw std::runtime_error("Live Link cannot create a SHA-256 builder");
            }
        }
        ~DigestBuilder()
        {
            CryptDestroyHash(_hash);
            CryptReleaseContext(_provider, 0u);
        }
        DigestBuilder(const DigestBuilder &) = delete;
        DigestBuilder &operator=(const DigestBuilder &) = delete;
        void Add(const void *bytes, size_t size)
        {
            const auto *cursor = static_cast<const BYTE *>(bytes);
            while (size != 0u)
            {
                const auto count = static_cast<DWORD>(std::min<size_t>(size, 64u * 1024u));
                if (!CryptHashData(_hash, cursor, count, 0u))
                    throw std::runtime_error("Live Link SHA-256 update failed");
                cursor += count;
                size -= count;
            }
        }
        String Finish()
        {
            std::array<BYTE, 32u> digest{};
            DWORD size = static_cast<DWORD>(digest.size());
            if (!CryptGetHashParam(_hash, HP_HASHVAL, digest.data(), &size, 0u) || size != digest.size())
                throw std::runtime_error("Live Link SHA-256 result is incomplete");
            constexpr char kDigits[] = "0123456789abcdef";
            String result(64u, '0');
            for (size_t index = 0u; index < digest.size(); ++index)
            {
                result[index * 2u] = kDigits[digest[index] >> 4u];
                result[index * 2u + 1u] = kDigits[digest[index] & 15u];
            }
            return result;
        }
    private:
        HCRYPTPROV _provider = 0u;
        HCRYPTHASH _hash = 0u;
    };

    inline String TextureVersionName(const String &key)
    {
        DigestBuilder hash;
        hash.Add(key.data(), key.size());
        return "v1_" + hash.Finish().substr(0u, 32u);
    }

    // Strict leases are command-local. The first cold preview keeps unhashed leases until preview readiness/reset,
    // blocking source writes/deletes during that batch; no file handle survives into an idle completed session.
    class SourceLease final
    {
    public:
        explicit SourceLease(const Path &path, const char **failure_stage = nullptr, bool hash_content = true)
        {
            try
            {
                if (failure_stage)
                    *failure_stage = "source_open";
                _file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
                BY_HANDLE_FILE_INFORMATION information{};
                if (_file == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(_file, &information)
                    || (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u)
                    throw std::runtime_error("Live Link source cannot acquire a stable read lease");
                _size = (static_cast<u64>(information.nFileSizeHigh) << 32u) | information.nFileSizeLow;
                if (!hash_content)
                {
                    CpuDiagnosticCollector::Count("live_link.source_read_leases_without_hash");
                    return;
                }
                CpuDiagnosticScope diagnostic_scope("live_link.reuse_source_hash");
                if (failure_stage)
                    *failure_stage = "source_hash";
                DigestBuilder hash;
                std::array<BYTE, 64u * 1024u> buffer{};
                u64 read_bytes = 0u;
                for (;;)
                {
                    DWORD count = 0u;
                    if (!ReadFile(_file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
                        throw std::runtime_error("Live Link source SHA-256 read failed");
                    if (count == 0u)
                        break;
                    hash.Add(buffer.data(), count);
                    read_bytes += count;
                }
                if (_size != read_bytes)
                    throw std::runtime_error("Live Link source SHA-256 result is incomplete");
                _digest = hash.Finish();
                CpuDiagnosticCollector::Count("live_link.reuse_source_hash_files");
                CpuDiagnosticCollector::Count("live_link.reuse_source_hash_bytes", _size);
            }
            catch (...)
            {
                if (_file != INVALID_HANDLE_VALUE)
                    CloseHandle(_file);
                _file = INVALID_HANDLE_VALUE;
                throw;
            }
        }
        ~SourceLease()
        {
            if (_file != INVALID_HANDLE_VALUE)
                CloseHandle(_file);
        }
        SourceLease(const SourceLease &) = delete;
        SourceLease &operator=(const SourceLease &) = delete;
        const String &Digest() const { return _digest; }
        u64 Size() const { return _size; }
    private:
        HANDLE _file = INVALID_HANDLE_VALUE;
        String _digest;
        u64 _size = 0u;
    };

    struct Fact
    {
        Guid _guid = Guid::EmptyGuid();
        String _uri;
        const Type *_type = nullptr;
        u64 _revision = 0u;
        std::weak_ptr<Object> _object;
        String _semantic;
        String _input;
        Path _source_path;
        String _source_hash;
    };

    class Cache final
    {
    public:
        explicit Cache(size_t max_entries = 16384u, size_t max_bytes = 64u * 1024u * 1024u)
            : _max_entries(max_entries), _max_bytes(max_bytes) {}
        const Fact *Find(const String &key)
        {
            const auto found = _entries.find(key);
            if (found == _entries.end())
                return nullptr;
            _lru.splice(_lru.begin(), _lru, found->second._position);
            return &found->second._fact;
        }
        bool Store(const String &key, Fact fact)
        {
            const size_t bytes = sizeof(Entry) + key.size() * 2u + fact._uri.size() + fact._semantic.size() + fact._input.size()
                + fact._source_path.native().size() * sizeof(Path::value_type) + fact._source_hash.size();
            if (_max_entries == 0u || bytes > _max_bytes)
                return false;
            try
            {
                const auto existing = _entries.find(key);
                if (existing != _entries.end())
                    Remove(existing);
                while (!_entries.empty() && (_entries.size() >= _max_entries || bytes > _max_bytes - _bytes))
                    Remove(_entries.find(_lru.back()));
                _lru.push_front(key);
                _entries.emplace(key, Entry{std::move(fact), bytes, _lru.begin()});
                _bytes += bytes;
                return true;
            }
            catch (...)
            {
                Clear();
                return false;
            }
        }
        void Clear() noexcept { _entries.clear(); _lru.clear(); _bytes = 0u; }
        size_t Size() const { return _entries.size(); }
        size_t Bytes() const { return _bytes; }
    private:
        struct Entry
        {
            Fact _fact;
            size_t _bytes;
            std::list<String>::iterator _position;
        };
        using Entries = std::unordered_map<String, Entry>;
        void Remove(Entries::iterator entry)
        {
            _bytes -= entry->second._bytes;
            _lru.erase(entry->second._position);
            _entries.erase(entry);
        }
        Entries _entries;
        std::list<String> _lru;
        size_t _bytes = 0u;
        size_t _max_entries;
        size_t _max_bytes;
    };
}
