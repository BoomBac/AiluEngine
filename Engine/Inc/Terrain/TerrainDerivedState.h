#pragma once

#include "Framework/Core/Types.h"

namespace Ailu
{
    enum class ETerrainDerivedState : u8
    {
        kNotRequired,
        kPending,
        kReady,
        kFailed,
        kStale,
        kUnsupported
    };

    inline const char *TerrainDerivedStateName(ETerrainDerivedState state)
    {
        switch (state)
        {
        case ETerrainDerivedState::kNotRequired: return "not_required";
        case ETerrainDerivedState::kPending: return "pending";
        case ETerrainDerivedState::kReady: return "ready";
        case ETerrainDerivedState::kFailed: return "failed";
        case ETerrainDerivedState::kStale: return "stale";
        case ETerrainDerivedState::kUnsupported: return "unsupported";
        }
        return "unsupported";
    }
}
