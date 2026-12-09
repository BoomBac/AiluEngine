#include "Render/ResourcePool.h"
#include "Render/GraphicsContext.h"

namespace Ailu::Render
{
    namespace FrameHelper
    {
        u64 GetFrameCout()
        {
            // Shared frontend/backend maintenance age; this is not a render submission identity.
            return GraphicsContext::Get().GetFrameCount();
        }
    }
}