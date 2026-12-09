#pragma once

#include "Framework/Core/CoreMinimal.h"

namespace Ailu::Render
{
    struct FrameTicket
    {
        u64 _frame_id = ~u64(0);
        u32 _slot_index = ~u32(0);
        u64 _slot_epoch = 0u;

        constexpr bool IsValid() const { return _frame_id != ~u64(0) && _slot_index != ~u32(0) && _slot_epoch != 0u; }
        bool operator==(const FrameTicket &) const = default;
    };
}
