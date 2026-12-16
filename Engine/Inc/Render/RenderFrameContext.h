#pragma once

#include "Framework/Core/Types.h"

namespace Ailu::Render
{
    class FrameResource;
    class FrameAllocator;

    struct RenderFrameContext
    {
        u64 _frame_index = 0u;
        FrameResource *_frame_resource = nullptr;
        u32 _frame_slot = 0u;
        FrameAllocator *_frame_allocator = nullptr;
        u64 _slot_epoch = 0u;
    };

}
