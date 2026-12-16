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

    // A command-local read lease proves that hashing, decoding and immutable copying see the same source bytes.
    // It never survives Apply/Begin and does not retain a user image handle while the session is idle.
    class SourceLease final
    {
    public:
        explicit SourceLease(const Path &path, const char **failure_stage = nullptr)
        {
            CpuDiagnosticScope diagnostic_scope("live_link.reuse_source_hash");
            try
            {
                if (failure_stage)
                    *failure_stage = "source_open";
                _file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
                BY_HANDLE_FILE_INFORMATION information{};
                if (_file == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(_file, &information)
                    || (information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u)
                    throw std::runtime_error("Live Link source cannot acquire a stable SHA-256 read lease");
                if (failure_stage)
                    *failure_stage = "source_hash";
                DigestBuilder hash;
                std::array<BYTE, 64u * 1024u> buffer{};
                for (;;)
                {
                    DWORD count = 0u;
                    if (!ReadFile(_file, buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr))
                        throw std::runtime_error("Live Link source SHA-256 read failed");
                    if (count == 0u)
                        break;
                    hash.Add(buffer.data(), count);
                    _size += count;
                }
                if (_size != ((static_cast<u64>(information.nFileSizeHigh) << 32u) | information.nFileSizeLow))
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
