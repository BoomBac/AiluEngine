#include "Framework/Common/Utils.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <cwchar>
#include <exception>
#include <format>
#include <limits>
#include <mutex>
#include <numeric>
#if AL_PLATFORM_WINDOWS
#include <Windows.h>
#endif
#undef max
#undef min

namespace Ailu
{
    static HashMap<std::thread::id, String> s_thread_names;
    static std::mutex s_thread_name_mutex;

    void SetThreadName(const String& name)
    {
        std::lock_guard<std::mutex> lock(s_thread_name_mutex);
#if AL_PLATFORM_WINDOWS
        SetThreadDescription(GetCurrentThread(), ToWChar(name).c_str());
#endif
        s_thread_names[std::this_thread::get_id()] = name;
    }
    const String& GetThreadName()
    {
        return GetThreadName(std::this_thread::get_id());
    }
    const String& GetThreadName(std::thread::id id)
    {
        std::lock_guard<std::mutex> lock(s_thread_name_mutex);
        auto it = s_thread_names.find(id);
        if (it == s_thread_names.end())
        {
            s_thread_names[id] = std::format("{}", *(u32*)&id);
        }
        return s_thread_names[id];
    }
    const HashMap<std::thread::id, String>& GetAllThreadNameMap()
    {
        return s_thread_names;
    }

}

namespace Ailu
{
    WString ToWChar(const char* multi_byte_str)
    {
        if (multi_byte_str == nullptr)
            return {};

        WString wide;
        Utf8ToWide(StringView(multi_byte_str, std::strlen(multi_byte_str)), wide);
        return wide;
    }

    WString ToWChar(const String& multi_byte_str)
    {
        WString wide;
        Utf8ToWide(StringView(multi_byte_str.data(), multi_byte_str.size()), wide);
        return wide;
    }

    String ToChar(const wchar_t* wide_str)
    {
        if (wide_str == nullptr)
            return {};

        String utf8;
        WideToUtf8(WStringView(wide_str, std::wcslen(wide_str)), utf8);
        return utf8;

    }

    String ToChar(const WString& wide_str)
    {
        String utf8;
        WideToUtf8(WStringView(wide_str.data(), wide_str.size()), utf8);
        return utf8;
    }

    namespace StringUtils
    {
        bool Equal(const String &a, const String &b, bool case_insensitive)
        {
            if (!case_insensitive)
                return a == b;
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char left, unsigned char right)
            {
                return std::tolower(left) == std::tolower(right);
            });
        }

        void RemoveSpaces(String& str)
        {
            str.erase(std::remove(str.begin(), str.end(), ' '), str.end());
        }

        void RemoveSpaces(WString& str)
        {
            str.erase(std::remove(str.begin(), str.end(), L' '), str.end());
        }

        String Trim(StringView str)
        {
            size_t first = str.find_first_not_of(" \t\n\r\f\v");
            if (first == String::npos)
            {
                return "";
            }
            size_t last = str.find_last_not_of(" \t\n\r\f\v");
            return String(str.substr(first, (last - first + 1)));
        }

        WString Trim(const WString& str)
        {
            size_t first = str.find_first_not_of(L" \t\n\r\f\v");
            if (first == String::npos)
            {
                return L"";
            }
            size_t last = str.find_last_not_of(L" \t\n\r\f\v");
            return str.substr(first, (last - first + 1));
        }

        Vector<String> Split(const String& input, const String& delimiter)
        {
            if (delimiter.empty())
                return {input};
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

        Vector<WString> Split(const WString& input, const WString& delimiter)
        {
            if (delimiter.empty())
                return {input};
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

        String Join(const Vector<String>& strings, const String& delimiter)
        {
            if (strings.empty())
                return "";
            return std::accumulate(strings.begin() + 1, strings.end(), strings[0],
                [&delimiter](const String& a, const String& b) {
                    return a + delimiter + b;
                });
        }

        String Join(const std::set<String>& strings, const String& delimiter)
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

        bool BeginWith(const String& s, const String& prefix)
        {
            if (s.length() < prefix.length())
                return false;
            return s.substr(0, prefix.length()) == prefix;
        }

        bool BeginWith(const WString& s, const WString& prefix)
        {
            if (s.length() < prefix.length())
                return false;
            return s.substr(0, prefix.length()) == prefix;
        }

        bool EndWith(const String& s, const String& prefix)
        {
            if (s.size() < prefix.size())
                return false;
            return s.rfind(prefix) == s.size() - prefix.size();
        }

        bool EndWith(const WString& s, const WString& prefix)
        {
            if (s.size() < prefix.size())
                return false;
            return s.rfind(prefix) == s.size() - prefix.size();
        }

        String SubStrRange(const String& s, const size_t& begin, const size_t& end)
        {
            if (end < begin)
                return s;
            return s.substr(begin, end - begin + 1);
        }

        WString SubStrRange(const WString& s, const size_t& begin, const size_t& end)
        {
            if (end < begin)
                return s;
            return s.substr(begin, end - begin + 1);
        }

        String ToLower(const String& s)
        {
            String result = s;
            std::transform(result.begin(), result.end(), result.begin(),
                [](unsigned char c) { return std::tolower(c); });
            return result;
        }

        String ToLowerAscii(StringView text)
        {
            String result(text);
            for (char &character : result)
            {
                if (character >= 'A' && character <= 'Z')
                    character = static_cast<char>(character + ('a' - 'A'));
            }
            return result;
        }

        String ToUpper(const String& s)
        {
            String result = s;
            std::transform(result.begin(), result.end(), result.begin(),
                [](unsigned char c) { return std::toupper(c); });
            return result;
        }

        std::optional<u32> ParseUInt32(const String &str)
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

        std::optional<i32> ParseInt32(const String &str)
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

        std::optional<f32> ParseFloat(const String &str)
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
}
