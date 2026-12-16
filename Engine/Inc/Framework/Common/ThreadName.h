#pragma once

#include "Framework/Platform/Api.h"
#include "Framework/Core/String.h"
#include <thread>

namespace Ailu
{
    AILU_API void SetThreadName(const String &name);
    AILU_API const String &GetThreadName();
    AILU_API const String &GetThreadName(std::thread::id id);
}
