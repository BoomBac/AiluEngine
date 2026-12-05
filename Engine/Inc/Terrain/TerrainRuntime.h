#pragma once

#include "Framework/Core/CoreMinimal.h"

namespace Ailu
{
    class TerrainAsset;

    enum class ETerrainDerivedState : u8
    {
        kNotRequired,
        kPending,
        kReady,
        kFailed,
        kStale,
        kUnsupported
    };

    inline constexpr const char *kTerrainShaderGuid = "f4f38abe-b1d7-4b98-92bc-2377e495a201";
    inline constexpr const char *kTerrainShaderUri = "engine://Shaders/hlsl/terrain_native.alasset";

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
