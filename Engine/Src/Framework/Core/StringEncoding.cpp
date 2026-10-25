#include "pch.h"
#include "Framework/Core/StringEncoding.h"

#include <Windows.h>

#include <limits>

namespace Ailu
{
    namespace
    {
        void SetConversionError(EStringConversionError *out_error, EStringConversionError error)
        {
            if (out_error != nullptr)
                *out_error = error;
        }

        EStringConversionError GetPlatformConversionError()
        {
            return GetLastError() == ERROR_NO_UNICODE_TRANSLATION
                       ? EStringConversionError::kInvalidSequence
                       : EStringConversionError::kPlatformFailure;
        }
    }

    bool Utf8ToWide(StringView utf8, WString &out_wide, EStringConversionError *out_error)
    {
        out_wide.clear();
        SetConversionError(out_error, EStringConversionError::kNone);

        if (utf8.empty())
            return true;
        if (utf8.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
        {
            SetConversionError(out_error, EStringConversionError::kInputTooLarge);
            return false;
        }

        const int input_length = static_cast<int>(utf8.size());
        const int output_length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), input_length,
                                                       nullptr, 0);
        if (output_length <= 0)
        {
            SetConversionError(out_error, GetPlatformConversionError());
            return false;
        }

        WString converted(static_cast<size_t>(output_length), L'\0');
        const int converted_length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), input_length,
                                                          converted.data(), output_length);
        if (converted_length != output_length)
        {
            converted.clear();
            SetConversionError(out_error, converted_length == 0 ? GetPlatformConversionError()
                                                                 : EStringConversionError::kPlatformFailure);
            return false;
        }

        out_wide.swap(converted);
        return true;
    }

    bool WideToUtf8(WStringView wide, String &out_utf8, EStringConversionError *out_error)
    {
        out_utf8.clear();
        SetConversionError(out_error, EStringConversionError::kNone);

        if (wide.empty())
            return true;
        if (wide.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
        {
            SetConversionError(out_error, EStringConversionError::kInputTooLarge);
            return false;
        }

        const int input_length = static_cast<int>(wide.size());
        const int output_length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), input_length,
                                                       nullptr, 0, nullptr, nullptr);
        if (output_length <= 0)
        {
            SetConversionError(out_error, GetPlatformConversionError());
            return false;
        }

        String converted(static_cast<size_t>(output_length), '\0');
        const int converted_length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), input_length,
                                                          converted.data(), output_length, nullptr, nullptr);
        if (converted_length != output_length)
        {
            converted.clear();
            SetConversionError(out_error, converted_length == 0 ? GetPlatformConversionError()
                                                                 : EStringConversionError::kPlatformFailure);
            return false;
        }

        out_utf8.swap(converted);
        return true;
    }
}
