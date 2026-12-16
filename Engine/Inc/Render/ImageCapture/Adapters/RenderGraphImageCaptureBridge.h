#pragma once

#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderGraph/RenderGraph.h"

namespace Ailu::Render
{
struct RenderViewContext;
struct RenderGraphCaptureSelector
{
    String _pass_name;
    u32 _pass_name_ordinal = 0u;
    String _resource_name;
    // The index is an input index for input captures and an output index for output captures.
    u32 _input_access_index = 0u;
    bool _capture_output = false;
    // RenderPipeline may execute the same pass once per camera in one engine frame.
    u32 _camera_ordinal = 0u;
    // Optional live observation scope. Defaults preserve legacy name/ordinal selectors.
    bool _match_view = false;
    u64 _view_id = 0u;
    u32 _pass_record_index = ~0u;
};

class AILU_API RenderGraphImageCaptureBridge final
{
public:
    static bool TryCapturePassInput(ImageCaptureSessionId session_id, RDG::RenderGraph &graph,
                                    const RDG::CompiledRenderPass &compiled_pass, u32 input_index,
                                    CommandBuffer &cmd, u64 source_frame_id = kInvalidRenderingFrameId, const RenderViewContext *view = nullptr);
    static bool TryCapturePassOutput(ImageCaptureSessionId session_id, RDG::RenderGraph &graph,
                                     const RDG::CompiledRenderPass &compiled_pass, u32 output_index,
                                     CommandBuffer &cmd, u64 source_frame_id = kInvalidRenderingFrameId, const RenderViewContext *view = nullptr);

    static void SetSelector(ImageCaptureSessionId session_id, RenderGraphCaptureSelector selector);
    static void RemoveSelector(ImageCaptureSessionId session_id);
    static void TryCaptureActivePassInputs(RDG::RenderGraph &graph, const RDG::CompiledRenderPass &compiled_pass,
                                           CommandBuffer &cmd, u64 view_id = 0u, u64 source_frame_id = kInvalidRenderingFrameId,
                                           const RenderViewContext *view = nullptr);
    static void TryCaptureActivePassOutputs(RDG::RenderGraph &graph, const RDG::CompiledRenderPass &compiled_pass,
                                            CommandBuffer &cmd, u64 view_id = 0u, u64 source_frame_id = kInvalidRenderingFrameId,
                                            const RenderViewContext *view = nullptr);
};
} // namespace Ailu::Render
