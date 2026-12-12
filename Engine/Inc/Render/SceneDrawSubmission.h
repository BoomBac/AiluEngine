#pragma once

#include "Render/DrawSubmission.h"
#include "Render/ShaderInterop.h"
#include <span>

namespace Ailu::Render
{
    class CommandBuffer;
    struct RenderableObjectData;

    struct QueuedDrawItem
    {
        PreparedDrawCommand _command{};
        CBufferPrimitiveDrawData _primitive_draw_data{};
        u32 _render_queue = 0u;
        f32 _view_depth = 0.0f;
        bool _submission_cache_hit = false;
    };

    AILU_API QueuedDrawItem MakeQueuedDrawItem(u32 render_queue, const RenderableObjectData &object, Material *material, u16 pass_index,
                                             bool force_alpha_test = false, u32 variant_override_hash = UINT32_MAX,
                                             u16 stencil_ref_override = UINT16_MAX);
    // Uploads this pass's complete primitive indirection table before recording any owning draw snapshot.
    AILU_API void EmitQueuedDraws(CommandBuffer *cmd, std::span<const QueuedDrawItem> items, EDrawSortPolicy policy = EDrawSortPolicy::kOpaque);
}
