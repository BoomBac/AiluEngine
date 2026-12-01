#pragma once

#include "Framework/Core/Types.h"
#include <string_view>

namespace Ailu
{
    enum class EMemoryTag : u16
    {
        kDefault,
        kCore,
        kEcs,
        kScene,
        kResource,
        kAsset,
        kRenderer,
        kRenderGraph,
        kSpriteBatch,
        kUi,
        kPhysics,
        kScript,
        kAudio,
        kJobSystem,
        kEditor,
        kTemporary,
        kCount,
    };

    constexpr std::string_view MemoryTagToString(EMemoryTag tag)
    {
        switch (tag)
        {
            case EMemoryTag::kDefault:
                return "Default";
            case EMemoryTag::kCore:
                return "Core";
            case EMemoryTag::kEcs:
                return "ECS";
            case EMemoryTag::kScene:
                return "Scene";
            case EMemoryTag::kResource:
                return "Resource";
            case EMemoryTag::kAsset:
                return "Asset";
            case EMemoryTag::kRenderer:
                return "Renderer";
            case EMemoryTag::kRenderGraph:
                return "RenderGraph";
            case EMemoryTag::kSpriteBatch:
                return "SpriteBatch";
            case EMemoryTag::kUi:
                return "UI";
            case EMemoryTag::kPhysics:
                return "Physics";
            case EMemoryTag::kScript:
                return "Script";
            case EMemoryTag::kAudio:
                return "Audio";
            case EMemoryTag::kJobSystem:
                return "JobSystem";
            case EMemoryTag::kEditor:
                return "Editor";
            case EMemoryTag::kTemporary:
                return "Temporary";
            case EMemoryTag::kCount:
            default:
                return "Invalid";
        }
    }
}// namespace Ailu
