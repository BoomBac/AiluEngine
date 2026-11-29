#pragma once
#include "Framework/Core/CoreMinimal.h"

namespace Ailu::Render
{
    // Producer data meaning, independent of storage format. Unspecified never authorizes a density integration.
    enum class EVolumeTextureAlphaInterpretation : u8 { kUnspecified, kDensity, kAccumulatedTransmittance };
}
