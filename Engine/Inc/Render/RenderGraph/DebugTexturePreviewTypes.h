#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"

namespace Ailu::Render
{
    class RenderTexture;

    struct DebugTexturePreviewSelection
    {
        String _resource_name;
        u32 _pass_record_index = ~0u;
        String _pass_name;
        u32 _access_index = 0u;
        bool _is_output = false;
    };

    struct DebugTexturePreviewResult
    {
        String _resource_name;
        Ref<RenderTexture> _texture;
        u64 _source_frame = 0u;
        u64 _request_generation = 0u;
    };
}
