#pragma once

#include "Framework/Core/Types.h"

namespace Ailu::ECS
{
    struct PoseHandle
    {
        u32 _id = 0u;

        [[nodiscard]] bool IsValid() const noexcept { return _id != 0u; }
        friend bool operator==(PoseHandle lhs, PoseHandle rhs) noexcept { return lhs._id == rhs._id; }
    };

    struct SkinHandle
    {
        u32 _id = 0u;

        [[nodiscard]] bool IsValid() const noexcept { return _id != 0u; }
        friend bool operator==(SkinHandle lhs, SkinHandle rhs) noexcept { return lhs._id == rhs._id; }
    };
}
