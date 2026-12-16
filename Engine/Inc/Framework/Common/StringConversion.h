#pragma once

#include "Framework/Platform/Api.h"
#include "Framework/Core/String.h"

namespace Ailu
{
    AILU_API WString ToWChar(const char* multi_byte_str);
    AILU_API WString ToWChar(const String& multi_byte_str);
    AILU_API String ToChar(const wchar_t* wide_str);
    AILU_API String ToChar(const WString& wide_str);
}
