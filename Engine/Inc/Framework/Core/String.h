#pragma once
#include <string>
#include <string_view>

namespace Ailu
{
    // String stores UTF-8 bytes. Its size is a byte count, not a Unicode code-point count.
    using String = std::string;
    // Windows uses UTF-16 code units for wchar_t. This alias is retained for native APIs.
    using WString = std::wstring;
    // StringView is a bounded view over UTF-8 bytes and may contain embedded NUL bytes.
    using StringView = std::string_view;
    // WStringView is a bounded view over UTF-16 code units on Windows.
    using WStringView = std::wstring_view;
}
