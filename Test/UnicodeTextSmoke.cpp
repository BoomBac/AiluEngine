#include "Framework/Common/Window.h"
#include "Framework/Core/StringEncoding.h"
#include "Framework/Events/KeyEvent.h"

#include <iostream>

namespace
{
    int s_failures = 0;

    void Expect(bool condition, const char *message)
    {
        if (!condition)
        {
            std::cerr << "FAIL: " << message << '\n';
            ++s_failures;
        }
    }
}

int main()
{
    using namespace Ailu;

    const WString wide_text{static_cast<wchar_t>(0x4E2D), static_cast<wchar_t>(0x6587),
                            static_cast<wchar_t>(0xD83D), static_cast<wchar_t>(0xDE00)};
    const String expected_utf8 = "\xE4\xB8\xAD\xE6\x96\x87\xF0\x9F\x98\x80";

    String utf8_text;
    Expect(WideToUtf8(wide_text, utf8_text) && utf8_text == expected_utf8, "wide text converts to UTF-8");
    WString round_trip;
    Expect(Utf8ToWide(utf8_text, round_trip) && round_trip == wide_text, "UTF-8 text round trips");

    TextInputEvent text_event(utf8_text);
    Expect(text_event.GetText() == expected_utf8 && text_event.GetEventType() == EEventType::kTextInput,
           "text input event preserves committed UTF-8");

    WindowProps utf8_props(expected_utf8);
    Expect(utf8_props.Title == expected_utf8, "UTF-8 WindowProps stores title directly");

    WString invalid_wide(1u, static_cast<wchar_t>(0xD800));
    Expect(!WideToUtf8(invalid_wide, utf8_text) && utf8_text.empty(), "invalid UTF-16 is rejected");

    if (s_failures == 0)
    {
        std::cout << "UnicodeTextSmoke: PASS\n";
        return 0;
    }
    std::cerr << "UnicodeTextSmoke: " << s_failures << " failure(s)\n";
    return 1;
}
