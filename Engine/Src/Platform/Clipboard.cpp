#include "pch.h"
#include "Platform/Clipboard.h"
#include "Framework/Core/StringEncoding.h"
#include <Windows.h>
#include <algorithm>
#include <cstring>

namespace Ailu
{
    bool Clipboard::SetText(const String &text)
    {
        HWND owner_window = GetActiveWindow();
        if (owner_window == nullptr)
            return false;
        WString wide_text;
        if (!Utf8ToWide(text, wide_text))
            return false;
        const SIZE_T byte_count = (wide_text.size() + 1u) * sizeof(wchar_t);
        HGLOBAL text_memory = GlobalAlloc(GMEM_MOVEABLE, byte_count);
        if (text_memory == nullptr)
            return false;
        auto *characters = static_cast<wchar_t *>(GlobalLock(text_memory));
        if (characters == nullptr)
        {
            GlobalFree(text_memory);
            return false;
        }
        std::memcpy(characters, wide_text.c_str(), byte_count);
        GlobalUnlock(text_memory);
        if (!OpenClipboard(owner_window))
        {
            GlobalFree(text_memory);
            return false;
        }
        const bool success = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, text_memory) != nullptr;
        CloseClipboard();
        if (!success)
            GlobalFree(text_memory);
        return success;
    }

    String Clipboard::GetText()
    {
        if (!OpenClipboard(nullptr))
            return {};
        HANDLE text_memory = GetClipboardData(CF_UNICODETEXT);
        auto *characters = text_memory ? static_cast<const wchar_t *>(GlobalLock(text_memory)) : nullptr;
        String text;
        if (characters != nullptr)
        {
            const size_t capacity = GlobalSize(text_memory) / sizeof(wchar_t);
            const auto *end = std::find(characters, characters + capacity, L'\0');
            if (end != characters + capacity)
                WideToUtf8(WStringView(characters, static_cast<size_t>(end - characters)), text);
            GlobalUnlock(text_memory);
        }
        CloseClipboard();
        return text;
    }
}
