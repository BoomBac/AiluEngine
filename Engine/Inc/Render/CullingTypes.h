#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Vector.h"

namespace Ailu::Render
{
    struct RenderableObjectData;
    using CullResult = Map<u32, Vector<RenderableObjectData>>;
}
