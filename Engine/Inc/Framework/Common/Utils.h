#pragma once
#ifndef __UTILS_H__
#define __UTILS_H__
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/StringEncoding.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Vector.h"
#include <algorithm>
#include <cstring>
#include <cctype>
#include <cwchar>
#include <numeric>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <thread>

namespace Ailu
{
    inline WString ToWChar(const char* multi_byte_str)
    {
        if (multi_byte_str == nullptr)
            return {};

        WString wide;
        Utf8ToWide(StringView(multi_byte_str, std::strlen(multi_byte_str)), wide);
        return wide;
    }

    inline WString ToWChar(const String& multi_byte_str)
    {
        WString wide;
        Utf8ToWide(StringView(multi_byte_str.data(), multi_byte_str.size()), wide);
        return wide;
    }

    inline String ToChar(const wchar_t* wide_str)
    {
        if (wide_str == nullptr)
            return {};

        String utf8;
        WideToUtf8(WStringView(wide_str, std::wcslen(wide_str)), utf8);
        return utf8;

    }


    inline String ToChar(const WString& wide_str)
    {
        String utf8;
        WideToUtf8(WStringView(wide_str.data(), wide_str.size()), utf8);
        return utf8;
    }
    AILU_API void SetThreadName(const String& name);
    AILU_API const String& GetThreadName();
    AILU_API const String& GetThreadName(std::thread::id id);
    AILU_API const HashMap<std::thread::id, String>& GetAllThreadNameMap();

    namespace StringUtils
    {
        inline bool Equal(const String &a, const String &b, bool case_insensitive = true)
        {
            if (!case_insensitive) return a == b;
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char left, unsigned char right)
            {
                return std::tolower(left) == std::tolower(right);
            });
        }

        /// <summary>
        /// 移除字符串中的所有空格
        /// </summary>
        /// <param name="str"></param>
        inline void RemoveSpaces(String& str)
        {
            str.erase(std::remove(str.begin(), str.end(), ' '), str.end());
        }
        /// <summary>
        /// 移除字符串中的所有空格
        /// </summary>
        /// <param name="str"></param>
        inline void RemoveSpaces(WString& str)
        {
            str.erase(std::remove(str.begin(), str.end(), L' '), str.end());
        }

        /// <summary>
        /// 移除字符串前后的空格和换行符
        /// </summary>
        /// <param name="str"></param>
        /// <returns></returns>
        inline String Trim(StringView str)
        {
            size_t first = str.find_first_not_of(" \t\n\r\f\v");
            if (first == String::npos)
            {
                return "";
            }
            size_t last = str.find_last_not_of(" \t\n\r\f\v");
            return String(str.substr(first, (last - first + 1)));
        }
        /// <summary>
        /// 移除字符串前后的空格和换行符
        /// </summary>
        /// <param name="str"></param>
        /// <returns></returns>
        inline WString Trim(const WString& str)
        {
            size_t first = str.find_first_not_of(L" \t\n\r\f\v");
            if (first == String::npos)
            {
                return L"";
            }
            size_t last = str.find_last_not_of(L" \t\n\r\f\v");
            return str.substr(first, (last - first + 1));
        }

        /// <summary>
        /// 按分隔符提取字符串
        /// </summary>
        /// <param name="input"></param>
        /// <param name="delimiter"></param>
        /// <returns></returns>
        inline Vector<String> Split(const String& input, const String& delimiter)
        {
            if (delimiter.empty()) return {input};
            Vector<String> tokens;
            size_t start = 0, end = 0;
            while ((end = input.find(delimiter, start)) != String::npos)
            {
                tokens.push_back(input.substr(start, end - start));
                start = end + delimiter.size();
            }
            tokens.push_back(input.substr(start));
            return tokens;
        }
        /// <summary>
        /// 按分隔符提取字符串
        /// </summary>
        /// <param name="input"></param>
        /// <param name="delimiter"></param>
        /// <returns></returns>
        inline Vector<WString> Split(const WString& input, const WString& delimiter)
        {
            if (delimiter.empty()) return {input};
            Vector<WString> tokens;
            size_t start = 0, end = 0;
            while ((end = input.find(delimiter, start)) != WString::npos)
            {
                tokens.push_back(input.substr(start, end - start));
                start = end + delimiter.size();
            }
            tokens.push_back(input.substr(start));
            return tokens;
        }


        inline String Join(const Vector<String>& strings, const String& delimiter)
        {
            if (strings.empty())
                return "";
            return std::accumulate(strings.begin() + 1, strings.end(), strings[0],
                [&delimiter](const String& a, const String& b) {
                    return a + delimiter + b;
                });
        }

        inline String Join(const std::set<String>& strings, const String& delimiter)
        {
            if (strings.empty())
                return "";
            auto iter = strings.begin();
            String result = *iter;
            ++iter;
            return std::accumulate(iter, strings.end(), result,
                [&delimiter](const String& a, const String& b) {
                    return a + delimiter + b;
                });
        }

        inline bool BeginWith(const String& s, const String& prefix)
        {
            if (s.length() < prefix.length()) return false;
            return s.substr(0, prefix.length()) == prefix;
        }
        inline bool BeginWith(const WString& s, const WString& prefix)
        {
            if (s.length() < prefix.length()) return false;
            return s.substr(0, prefix.length()) == prefix;
        }
        inline bool EndWith(const String& s, const String& prefix)
        {
            if (s.size() < prefix.size())
                return false;
            return s.rfind(prefix) == s.size() - prefix.size();
        }
        inline bool EndWith(const WString& s, const WString& prefix)
        {
            if (s.size() < prefix.size())
                return false;
            return s.rfind(prefix) == s.size() - prefix.size();
        }

        //[begin,end]
        inline String SubStrRange(const String& s, const size_t& begin, const size_t& end)
        {
            if (end < begin) return s;
            return s.substr(begin, end - begin + 1);
        }
        //[begin,end]
        inline WString SubStrRange(const WString& s, const size_t& begin, const size_t& end)
        {
            if (end < begin) return s;
            return s.substr(begin, end - begin + 1);
        }

        inline String ToLower(const String& s)
        {
            String result = s;
            std::transform(result.begin(), result.end(), result.begin(),
                [](unsigned char c) { return std::tolower(c); });
            return result;
        }

        inline String ToLowerAscii(StringView text)
        {
            String result(text);
            for (char &character : result)
            {
                if (character >= 'A' && character <= 'Z') character = static_cast<char>(character + ('a' - 'A'));
            }
            return result;
        }

        inline String ToUpper(const String& s)
        {
            String result = s;
            std::transform(result.begin(), result.end(), result.begin(),
                [](unsigned char c) { return std::toupper(c); });
            return result;
        }
#undef max
#undef min
        inline std::optional<u32> ParseUInt32(const String &str)
        {
            try
            {
                size_t idx;
                unsigned long value = std::stoul(str, &idx, 10);
                if (idx != str.size() || value > std::numeric_limits<u32>::max())
                {
                    return std::nullopt;
                }
                return static_cast<u32>(value);
            }
            catch (const std::exception&)
            {
                return std::nullopt;
            }
        }

        inline std::optional<i32> ParseInt32(const String &str)
        {
            try
            {
                size_t idx;
                long value = std::stol(str, &idx, 10);
                if (idx != str.size() || value < std::numeric_limits<i32>::min() || value > std::numeric_limits<i32>::max())
                {
                    return std::nullopt;
                }
                return static_cast<i32>(value);
            }
            catch (const std::exception&)
            {
                return std::nullopt;
            }
        }

        inline std::optional<f32> ParseFloat(const String &str)
        {
            try
            {
                size_t idx;
                float value = std::stof(str, &idx);
                if (idx != str.size())
                {
                    return std::nullopt;
                }
                return value;
            }
            catch (const std::exception&)
            {
                return std::nullopt;
            }
        }

    }
    namespace su = StringUtils;

}

#endif // !UTILS_H__
