#pragma once

#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Types.h"
#include <cstring>
#include <limits>
#include <span>
#include <stdexcept>
#include <type_traits>

namespace Ailu::AssetBinary
{
    template<typename T>
    void AppendValue(Vector<u8> &data, const T &value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto *begin = reinterpret_cast<const u8 *>(&value);
        data.insert(data.end(), begin, begin + sizeof(T));
    }

    template<typename T>
    bool ReadValue(std::span<const u8> data, size_t &offset, T &value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        if (offset > data.size() || sizeof(T) > data.size() - offset) return false;
        std::memcpy(&value, data.data() + offset, sizeof(T));
        offset += sizeof(T);
        return true;
    }

    inline void AppendString(Vector<u8> &data, const String &value)
    {
        if (value.size() > std::numeric_limits<u32>::max()) throw std::length_error("Asset string exceeds u32 length");
        AppendValue(data, static_cast<u32>(value.size()));
        data.insert(data.end(), value.begin(), value.end());
    }

    inline bool ReadString(std::span<const u8> data, size_t &offset, String &value)
    {
        u32 length = 0u;
        if (!ReadValue(data, offset, length) || length > data.size() - offset) return false;
        value.assign(reinterpret_cast<const char *>(data.data() + offset), length);
        offset += length;
        return true;
    }
}
