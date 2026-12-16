#pragma once


#include "Framework/Platform/Api.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Types.h"

namespace Ailu
{
    enum class EStringConversionError : u8
    {
        kNone,
        kInvalidSequence,
        kInputTooLarge,
        kPlatformFailure
    };

    // Converts a bounded UTF-8 byte view to UTF-16 code units on Windows.
    // On success, out_wide is replaced. On failure, out_wide is cleared.
    AILU_API bool Utf8ToWide(StringView utf8, WString &out_wide,
                             EStringConversionError *out_error = nullptr);

    // Converts a bounded UTF-16 code-unit view to UTF-8 bytes.
    // On success, out_utf8 is replaced. On failure, out_utf8 is cleared.
    AILU_API bool WideToUtf8(WStringView wide, String &out_utf8,
                             EStringConversionError *out_error = nullptr);
}
