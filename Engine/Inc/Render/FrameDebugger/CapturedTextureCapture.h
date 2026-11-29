#pragma once

#include "Framework/Core/CoreMinimal.h"

namespace Ailu::Render
{
    class CommandBuffer;
    namespace RDG { class RenderGraph; struct CompiledRenderPass; struct RenderGraphDebugSnapshot; }
}

namespace Ailu::Render::FrameDebugger
{
    class FrameCaptureSession;
    // Frontend capture orchestration over the existing per-pass ImageCapture readback/fence transport.
    class CapturedTextureCapture final
    {
    public:
        static void PrepareGraph(FrameCaptureSession &session, const RDG::RenderGraphDebugSnapshot &snapshot);
        static void RecordPass(FrameCaptureSession &session, RDG::RenderGraph &graph, const RDG::CompiledRenderPass &pass,
            CommandBuffer &cmd, const RDG::RenderGraphDebugSnapshot &snapshot, bool is_output);
        static void Seal(FrameCaptureSession &session);
    };
}
