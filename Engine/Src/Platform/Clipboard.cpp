#include "pch.h"
#include "Platform/Clipboard.h"

namespace Ailu
{
    bool Clipboard::SetText(const String &text)
    {
        HWND owner_window = GetActiveWindow();
        if (owner_window == nullptr)
            return false;
        const int character_count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(), -1, nullptr, 0);
        if (character_count == 0)
            return false;
        const SIZE_T byte_count = static_cast<SIZE_T>(character_count) * sizeof(wchar_t);
        HGLOBAL text_memory = GlobalAlloc(GMEM_MOVEABLE, byte_count);
        if (text_memory == nullptr)
            return false;
        auto *characters = static_cast<wchar_t *>(GlobalLock(text_memory));
        if (characters == nullptr)
        {
            GlobalFree(text_memory);
            return false;
        }
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.c_str(), -1, characters, character_count);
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
            const int byte_count = WideCharToMultiByte(CP_UTF8, 0, characters, -1, nullptr, 0, nullptr, nullptr);
            if (byte_count > 0)
            {
                text.resize(static_cast<size_t>(byte_count));
                WideCharToMultiByte(CP_UTF8, 0, characters, -1, text.data(), byte_count, nullptr, nullptr);
                text.pop_back();
            }
            GlobalUnlock(text_memory);
        }
        CloseClipboard();
        return text;
    }
}
