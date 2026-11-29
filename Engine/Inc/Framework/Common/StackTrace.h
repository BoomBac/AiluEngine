#pragma once
#ifndef __STACK_TRACE__
#define __STACK_TRACE__
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"

namespace Ailu
{
    class AILU_API StackTrace
    {
    public:
        static String Capture(u16 max_frames = 62);
    };
}// namespace Ailu
#endif//__STACK_TRACE__
