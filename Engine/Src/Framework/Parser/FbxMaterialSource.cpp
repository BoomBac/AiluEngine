#include "Framework/Parser/FbxMaterialSource.h"
#include <charconv>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>

namespace Ailu
{
    namespace
    {
        template<typename T>
        bool ReadValue(StringView bytes, size_t &offset, T &value)
        {
            if (offset > bytes.size() || bytes.size() - offset < sizeof(T)) return false;
            std::memcpy(&value, bytes.data() + offset, sizeof(T));
            offset += sizeof(T);
            return true;
        }

        bool AddMaterial(Map<String, u64> &ids, String name, u64 id)
        {
            name.resize(name.find('\0') == String::npos ? name.size() : name.find('\0'));
            if (name.starts_with("Material::")) name.erase(0u, 10u);
            return id != 0u && !name.empty() && ids.emplace(std::move(name), id).second;
        }

        struct Record
        {
            u64 _end = 0u;
            u64 _property_count = 0u;
            u64 _property_size = 0u;
            StringView _name;
            size_t _properties = 0u;
        };

        bool ReadRecord(StringView bytes, size_t offset, bool large, Record &record)
        {
            if (large)
            {
                if (!ReadValue(bytes, offset, record._end) || !ReadValue(bytes, offset, record._property_count) ||
                    !ReadValue(bytes, offset, record._property_size)) return false;
            }
            else
            {
                u32 end = 0u, count = 0u, size = 0u;
                if (!ReadValue(bytes, offset, end) || !ReadValue(bytes, offset, count) ||
                    !ReadValue(bytes, offset, size))
                    return false;
                record._end = end;
                record._property_count = count;
                record._property_size = size;
            }
            u8 name_size = 0u;
            if (!ReadValue(bytes, offset, name_size)) return false;
            if (record._end == 0u) return true;
            if (record._end > bytes.size() || record._end <= offset || name_size > record._end - offset) return false;
            record._name = bytes.substr(offset, name_size);
            record._properties = offset + name_size;
            return record._property_size <= record._end - record._properties;
        }

        bool ReadBinary(StringView bytes, Map<String, u64> &ids)
        {
            size_t offset = 23u;
            u32 version = 0u;
            if (!ReadValue(bytes, offset, version) || version < 7000u) return false;
            const bool large = version >= 7500u;
            while (offset < bytes.size())
            {
                Record root;
                if (!ReadRecord(bytes, offset, large, root)) return false;
                if (root._end == 0u) return false;
                if (root._name == "Objects")
                {
                    offset = root._properties + static_cast<size_t>(root._property_size);
                    while (offset < root._end)
                    {
                        Record child;
                        if (!ReadRecord(bytes, offset, large, child) || child._end > root._end) return false;
                        if (child._end == 0u) return true;
                        if (child._name == "Material")
                        {
                            const auto properties = bytes.substr(child._properties,
                                                                 static_cast<size_t>(child._property_size));
                            size_t cursor = 0u;
                            char type = 0;
                            u64 id = 0u;
                            u32 name_size = 0u;
                            if (child._property_count < 2u || !ReadValue(properties, cursor, type) || type != 'L' ||
                                !ReadValue(properties, cursor, id) || !ReadValue(properties, cursor, type) ||
                                type != 'S' ||
                                !ReadValue(properties, cursor, name_size) || name_size > properties.size() - cursor ||
                                !AddMaterial(ids, String(properties.substr(cursor, name_size)), id)) return false;
                        }
                        offset = static_cast<size_t>(child._end);
                    }
                    return true;
                }
                offset = static_cast<size_t>(root._end);
            }
            return false;
        }

        void Skip(StringView text, size_t &offset)
        {
            while (offset < text.size())
            {
                if (text[offset] == ';')
                    while (offset < text.size() && text[offset] != '\n') ++offset;
                else if (text[offset] == ' ' || text[offset] == '\t' || text[offset] == '\r' || text[offset] == '\n')
                    ++offset;
                else break;
            }
        }

        bool ReadQuoted(StringView text, size_t &offset, String &value)
        {
            if (offset == text.size() || text[offset++] != '"') return false;
            while (offset < text.size())
            {
                char character = text[offset++];
                if (character == '"') return true;
                if (character == '\\')
                {
                    if (offset == text.size()) return false;
                    character = text[offset++];
                }
                value.push_back(character);
            }
            return false;
        }

        bool ReadAscii(StringView text, Map<String, u64> &ids)
        {
            size_t offset = 0u;
            u32 depth = 0u;
            bool objects = false;
            while (offset < text.size())
            {
                Skip(text, offset);
                if (offset == text.size()) break;
                const char character = text[offset];
                if (character == '"')
                {
                    String ignored;
                    if (!ReadQuoted(text, offset, ignored)) return false;
                }
                else if (character == '{') { ++depth; ++offset; }
                else if (character == '}')
                {
                    if (depth == 0u) return false;
                    if (--depth == 0u && objects) return true;
                    ++offset;
                }
                else if ((character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
                         character == '_')
                {
                    const size_t start = offset++;
                    while (offset < text.size() &&
                           (std::isalnum(static_cast<unsigned char>(text[offset])) || text[offset] == '_'))
                        ++offset;
                    const auto field = text.substr(start, offset - start);
                    Skip(text, offset);
                    if (offset == text.size() || text[offset] != ':') continue;
                    ++offset;
                    Skip(text, offset);
                    if (depth == 0u && field == "Objects") objects = true;
                    if (objects && depth == 1u && field == "Material")
                    {
                        u64 id = 0u;
                        const auto number = std::from_chars(text.data() + offset, text.data() + text.size(), id);
                        if (number.ec != std::errc{}) return false;
                        offset = static_cast<size_t>(number.ptr - text.data());
                        Skip(text, offset);
                        if (offset == text.size() || text[offset++] != ',') return false;
                        Skip(text, offset);
                        String name;
                        if (!ReadQuoted(text, offset, name) || !AddMaterial(ids, std::move(name), id)) return false;
                    }
                }
                else ++offset;
            }
            return false;
        }
    }

    bool ReadFbxMaterialSourceIds(const Path &path, Map<String, u64> &ids, String &error)
    {
        std::ifstream input(path, std::ios::binary);
        const String bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        Map<String, u64> result;
        const bool binary = bytes.size() >= 23u && bytes.compare(0u, 23u, "Kaydara FBX Binary  \0\x1a\0", 23u) == 0;
        if (!input.is_open() || input.bad() || bytes.empty() ||
            !(binary ? ReadBinary(bytes, result) : ReadAscii(bytes, result)))
        {
            ids.clear();
            error = "Invalid FBX material records or ambiguous material names";
            return false;
        }
        std::set<u64> unique_ids;
        for (const auto &[name, id] : result)
            if (!unique_ids.emplace(id).second)
            {
                ids.clear();
                error = "Duplicate FBX source material UID";
                return false;
            }
        ids = std::move(result);
        error.clear();
        return true;
    }
}
