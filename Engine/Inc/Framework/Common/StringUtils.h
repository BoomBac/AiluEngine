#pragma once

#include "Framework/Platform/Api.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Types.h"
#include "Framework/Core/Containers/Vector.h"
#include <optional>
#include <set>

namespace Ailu
{
    namespace StringUtils
    {
        AILU_API bool Equal(const String &a, const String &b, bool case_insensitive = true);
        AILU_API void RemoveSpaces(String& str);
        AILU_API void RemoveSpaces(WString& str);
        AILU_API String Trim(StringView str);
        AILU_API WString Trim(const WString& str);
        AILU_API Vector<String> Split(const String& input, const String& delimiter);
        AILU_API Vector<WString> Split(const WString& input, const WString& delimiter);
        AILU_API String Join(const Vector<String>& strings, const String& delimiter);
        AILU_API String Join(const std::set<String>& strings, const String& delimiter);
        AILU_API bool BeginWith(const String& s, const String& prefix);
        AILU_API bool BeginWith(const WString& s, const WString& prefix);
        AILU_API bool EndWith(const String& s, const String& prefix);
        AILU_API bool EndWith(const WString& s, const WString& prefix);
        AILU_API String SubStrRange(const String& s, const size_t& begin, const size_t& end);
        AILU_API WString SubStrRange(const WString& s, const size_t& begin, const size_t& end);
        AILU_API String ToLower(const String& s);
        AILU_API String ToLowerAscii(StringView text);
        AILU_API String ToUpper(const String& s);
        AILU_API std::optional<u32> ParseUInt32(const String &str);
        AILU_API std::optional<i32> ParseInt32(const String &str);
        AILU_API std::optional<f32> ParseFloat(const String &str);
    }
    namespace su = StringUtils;
}
