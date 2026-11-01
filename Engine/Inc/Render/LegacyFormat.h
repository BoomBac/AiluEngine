#pragma once

#include "Framework/Platform/Api.h"
#include "Render/AlgFormat.h"
#include "RHI/Types/Format.h"

namespace Ailu::RHI
{
    // Serialized EALGFormat values remain unchanged. Typeless/plane-only legacy values are not public pixel formats.
    AILU_API EFormatStatus ToPixelFormat(EALGFormat legacy_format, EPixelFormat &format);
    AILU_API EFormatStatus FromPixelFormat(EPixelFormat format, EALGFormat &legacy_format);
}
