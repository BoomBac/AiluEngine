#pragma once

#include "Framework/Platform/Api.h"
#include "Framework/Core/String.h"

namespace Ailu
{
    class AILU_API Clipboard
    {
    public:
        static bool SetText(const String &text);
        static String GetText();
    };
}
