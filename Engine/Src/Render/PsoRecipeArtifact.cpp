#include "Render/PsoRecipeArtifact.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <tuple>

namespace Ailu::Render
{
    namespace
    {
        constexpr std::uint32_t kPsoRecipeMagic = 0x524f5350u; // "PSOR" in little-endian bytes.
        constexpr std::size_t kHeaderBytes = sizeof(std::uint32_t) * 5u + sizeof(std::uint64_t) * 2u;
        constexpr std::size_t kMaxFileBytes = kPsoRecipeMaxFileBytes;
        constexpr std::uint32_t kMaxRecordCount = 100'000u;
        constexpr std::uint32_t kMaxStringBytes = 4'096u;
        constexpr std::uint32_t kMaxKeywordCount = 256u;
        constexpr std::uint32_t kMaxStateBytes = 1u * 1024u * 1024u;

        void SetError(std::string *error, const char *message)
        {
            if (error)
                *error = message;
        }

        class Writer
        {
        public:
            void U8(std::uint8_t value) { _bytes.push_back(value); }

            void U32(std::uint32_t value)
            {
                for (unsigned shift = 0; shift < 32; shift += 8)
                    U8(static_cast<std::uint8_t>(value >> shift));
            }

            void U64(std::uint64_t value)
            {
                U32(static_cast<std::uint32_t>(value));
                U32(static_cast<std::uint32_t>(value >> 32));
            }

            void Key(const PsoKey &key)
            {
                U64(key._low);
                U64(key._high);
            }

            void String(const std::string &value)
            {
                U32(static_cast<std::uint32_t>(value.size()));
                _bytes.insert(_bytes.end(), value.begin(), value.end());
            }

            void Bytes(std::span<const std::uint8_t> bytes)
            {
                U32(static_cast<std::uint32_t>(bytes.size()));
                _bytes.insert(_bytes.end(), bytes.begin(), bytes.end());
            }

            std::vector<std::uint8_t> _bytes;
        };

        class Reader
        {
        public:
            explicit Reader(std::span<const std::uint8_t> bytes) : _bytes(bytes) {}

            bool U8(std::uint8_t &value)
            {
                if (_offset >= _bytes.size())
                    return false;
                value = _bytes[_offset++];
                return true;
            }

            bool U32(std::uint32_t &value)
            {
                std::uint8_t bytes[4]{};
                if (!U8(bytes[0]) || !U8(bytes[1]) || !U8(bytes[2]) || !U8(bytes[3]))
                    return false;
                value = static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8) |
                    (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
                return true;
            }

            bool U64(std::uint64_t &value)
            {
                std::uint32_t low = 0;
                std::uint32_t high = 0;
                if (!U32(low) || !U32(high))
                    return false;
                value = static_cast<std::uint64_t>(low) | (static_cast<std::uint64_t>(high) << 32);
                return true;
            }

            bool Key(PsoKey &key)
            {
                return U64(key._low) && U64(key._high);
            }

            bool String(std::string &value)
            {
                std::uint32_t size = 0;
                if (!U32(size) || size > kMaxStringBytes || size > Remaining())
                    return false;
                const auto *begin = reinterpret_cast<const char *>(_bytes.data() + _offset);
                if (std::memchr(begin, '\0', size) != nullptr)
                    return false;
                value.assign(begin, size);
                _offset += size;
                return true;
            }

            bool Bytes(std::vector<std::uint8_t> &value, std::uint32_t max_size)
            {
                std::uint32_t size = 0;
                if (!U32(size) || size > max_size || size > Remaining())
                    return false;
                value.assign(_bytes.begin() + _offset, _bytes.begin() + _offset + size);
                _offset += size;
                return true;
            }

            bool IsAtEnd() const { return _offset == _bytes.size(); }

        private:
            std::size_t Remaining() const { return _bytes.size() - _offset; }

            std::span<const std::uint8_t> _bytes;
            std::size_t _offset = 0;
        };

        bool IsValidPipelineType(EPsoRecipePipelineType type)
        {
            return type == EPsoRecipePipelineType::kGraphics || type == EPsoRecipePipelineType::kCompute;
        }

        bool HasNul(const std::string &value)
        {
            return value.find('\0') != std::string::npos;
        }

        bool ValidateRecord(const PsoRecipeArtifact &record, std::string *error)
        {
            if (!IsValidPipelineType(record._pipeline_type))
            {
                SetError(error, "invalid pipeline type");
                return false;
            }
            if (record._logical_shader_uri.empty() || record._shader_domain.empty() ||
                record._pass_or_kernel_name.empty())
            {
                SetError(error, "recipe logical identity is incomplete");
                return false;
            }
            for (const auto *value : {&record._logical_shader_uri, &record._shader_domain,
                                      &record._pass_or_kernel_name, &record._last_seen_build})
            {
                if (value->size() > kMaxStringBytes || HasNul(*value))
                {
                    SetError(error, "recipe string exceeds the limit or contains NUL");
                    return false;
                }
            }
            if (record._variant_keywords.size() > kMaxKeywordCount)
            {
                SetError(error, "recipe keyword count exceeds the limit");
                return false;
            }
            for (const auto &keyword : record._variant_keywords)
            {
                if (keyword.size() > kMaxStringBytes || HasNul(keyword))
                {
                    SetError(error, "recipe keyword exceeds the limit or contains NUL");
                    return false;
                }
            }
            if (record._state._schema_version != kPsoRecipeStateSchemaVersion ||
                record._state._backend != kPsoRecipeBackendDx12 ||
                record._state._canonical_bytes.empty() || record._state._canonical_bytes.size() > kMaxStateBytes)
            {
                SetError(error, "invalid recipe state schema or size");
                return false;
            }
            return true;
        }

        auto KeyTuple(const PsoKey &key)
        {
            return std::tie(key._high, key._low);
        }

        bool SameIdentity(const PsoRecipeArtifact &left, const PsoRecipeArtifact &right)
        {
            return left._pipeline_type == right._pipeline_type && left._logical_shader_uri == right._logical_shader_uri &&
                left._shader_domain == right._shader_domain && left._pass_or_kernel_name == right._pass_or_kernel_name &&
                left._pass_or_kernel_index == right._pass_or_kernel_index &&
                left._variant_identity == right._variant_identity && left._variant_keywords == right._variant_keywords &&
                left._artifact_fingerprint == right._artifact_fingerprint &&
                left._artifact_content_revision == right._artifact_content_revision && left._state == right._state;
        }

        bool IdentityLess(const PsoRecipeArtifact &left, const PsoRecipeArtifact &right)
        {
            return std::tuple{static_cast<std::uint8_t>(left._pipeline_type), left._logical_shader_uri,
                               left._shader_domain, left._pass_or_kernel_name, left._pass_or_kernel_index,
                               left._variant_identity, left._variant_keywords, left._artifact_fingerprint._high,
                               left._artifact_fingerprint._low, left._artifact_content_revision, left._state._schema_version,
                               left._state._backend, left._state._canonical_bytes} <
                std::tuple{static_cast<std::uint8_t>(right._pipeline_type), right._logical_shader_uri,
                           right._shader_domain, right._pass_or_kernel_name, right._pass_or_kernel_index,
                           right._variant_identity, right._variant_keywords, right._artifact_fingerprint._high,
                           right._artifact_fingerprint._low, right._artifact_content_revision, right._state._schema_version,
                           right._state._backend, right._state._canonical_bytes};
        }

        void WriteRecord(Writer &writer, const PsoRecipeArtifact &record)
        {
            writer.U8(static_cast<std::uint8_t>(record._pipeline_type));
            writer.String(record._logical_shader_uri);
            writer.String(record._shader_domain);
            writer.String(record._pass_or_kernel_name);
            writer.U32(record._pass_or_kernel_index);
            writer.U64(record._variant_identity);
            writer.U32(static_cast<std::uint32_t>(record._variant_keywords.size()));
            for (const auto &keyword : record._variant_keywords)
                writer.String(keyword);
            writer.Key(record._artifact_fingerprint);
            writer.U64(record._artifact_content_revision);
            writer.U32(record._state._schema_version);
            writer.U32(record._state._backend);
            writer.Bytes(record._state._canonical_bytes);
            writer.Key(record._source_pso_key);
            writer.U64(record._usage_count);
            writer.String(record._last_seen_build);
        }

        bool ReadRecord(Reader &reader, PsoRecipeArtifact &record)
        {
            std::uint8_t type = 0;
            std::uint32_t keyword_count = 0;
            if (!reader.U8(type) || !reader.String(record._logical_shader_uri) ||
                !reader.String(record._shader_domain) || !reader.String(record._pass_or_kernel_name) ||
                !reader.U32(record._pass_or_kernel_index) || !reader.U64(record._variant_identity) ||
                !reader.U32(keyword_count) || keyword_count > kMaxKeywordCount)
                return false;
            record._pipeline_type = static_cast<EPsoRecipePipelineType>(type);
            record._variant_keywords.resize(keyword_count);
            for (auto &keyword : record._variant_keywords)
            {
                if (!reader.String(keyword))
                    return false;
            }
            return reader.Key(record._artifact_fingerprint) && reader.U64(record._artifact_content_revision) &&
                reader.U32(record._state._schema_version) && reader.U32(record._state._backend) &&
                reader.Bytes(record._state._canonical_bytes, kMaxStateBytes) && reader.Key(record._source_pso_key) &&
                reader.U64(record._usage_count) && reader.String(record._last_seen_build);
        }
    }

    bool CanonicalizePsoRecipeSet(PsoRecipeSet &recipes, std::string *error)
    {
        if (recipes._records.size() > kMaxRecordCount)
        {
            SetError(error, "recipe record count exceeds the limit");
            return false;
        }
        for (auto &record : recipes._records)
        {
            if (!ValidateRecord(record, error))
                return false;
            std::sort(record._variant_keywords.begin(), record._variant_keywords.end());
            record._variant_keywords.erase(
                std::unique(record._variant_keywords.begin(), record._variant_keywords.end()), record._variant_keywords.end());
        }
        std::sort(recipes._records.begin(), recipes._records.end(), IdentityLess);
        std::vector<PsoRecipeArtifact> merged;
        merged.reserve(recipes._records.size());
        for (auto &record : recipes._records)
        {
            if (merged.empty() || !SameIdentity(merged.back(), record))
            {
                merged.push_back(std::move(record));
                continue;
            }
            auto &existing = merged.back();
            const auto max_usage = std::numeric_limits<std::uint64_t>::max();
            if (max_usage - existing._usage_count < record._usage_count)
                existing._usage_count = max_usage;
            else
                existing._usage_count += record._usage_count;
            if (existing._last_seen_build < record._last_seen_build)
                existing._last_seen_build = record._last_seen_build;
            if (KeyTuple(record._source_pso_key) < KeyTuple(existing._source_pso_key))
                existing._source_pso_key = record._source_pso_key;
        }
        recipes._records = std::move(merged);
        return true;
    }

    bool SerializePsoRecipeSet(const PsoRecipeSet &recipes, std::vector<std::uint8_t> &data, std::string *error)
    {
        PsoRecipeSet canonical = recipes;
        if (!CanonicalizePsoRecipeSet(canonical, error))
            return false;
        Writer payload;
        for (const auto &record : canonical._records)
            WriteRecord(payload, record);
        if (payload._bytes.size() > kMaxFileBytes - kHeaderBytes)
        {
            SetError(error, "recipe payload exceeds the file limit");
            return false;
        }
        const auto checksum = HashPsoBytes(payload._bytes);
        Writer output;
        output.U32(kPsoRecipeMagic);
        output.U32(kPsoRecipeSchemaVersion);
        output.U32(kPsoRecipeBackendDx12);
        output.U32(static_cast<std::uint32_t>(canonical._records.size()));
        output.U32(static_cast<std::uint32_t>(payload._bytes.size()));
        output.Key(checksum);
        output._bytes.insert(output._bytes.end(), payload._bytes.begin(), payload._bytes.end());
        data = std::move(output._bytes);
        return true;
    }

    bool DeserializePsoRecipeSet(std::span<const std::uint8_t> data, PsoRecipeSet &recipes, std::string *error)
    {
        if (data.size() < kHeaderBytes || data.size() > kMaxFileBytes)
        {
            SetError(error, "recipe file size is invalid");
            return false;
        }
        Reader reader(data);
        std::uint32_t magic = 0;
        std::uint32_t version = 0;
        std::uint32_t backend = 0;
        std::uint32_t record_count = 0;
        std::uint32_t payload_size = 0;
        PsoKey checksum;
        if (!reader.U32(magic) || !reader.U32(version) || !reader.U32(backend) || !reader.U32(record_count) ||
            !reader.U32(payload_size) || !reader.Key(checksum))
        {
            SetError(error, "recipe header is truncated");
            return false;
        }
        if (magic != kPsoRecipeMagic || version != kPsoRecipeSchemaVersion || backend != kPsoRecipeBackendDx12 ||
            record_count > kMaxRecordCount || payload_size != data.size() - kHeaderBytes)
        {
            SetError(error, "recipe header is invalid");
            return false;
        }
        const auto payload = data.subspan(kHeaderBytes, payload_size);
        if (HashPsoBytes(payload) != checksum)
        {
            SetError(error, "recipe checksum mismatch");
            return false;
        }
        Reader payload_reader(payload);
        PsoRecipeSet parsed;
        parsed._records.resize(record_count);
        for (auto &record : parsed._records)
        {
            if (!ReadRecord(payload_reader, record))
            {
                SetError(error, "recipe record is truncated or invalid");
                return false;
            }
        }
        if (!payload_reader.IsAtEnd() || !CanonicalizePsoRecipeSet(parsed, error))
            return false;
        recipes = std::move(parsed);
        return true;
    }
}
