#pragma once

#include "Render/ImageCapture/ImageCaptureTypes.h"
#include "Render/RenderingStates.h"

namespace Ailu::Render
{
class CommandBuffer;
class Texture;

// Source identity is independent of the backend progress used for capture timeouts.
enum class EImageCaptureFrameDomain : u8
{
    kSubmissionFrame,
    kLegacyBackendProgress
};
class AILU_API ImageCaptureService final
{
public:
    static ImageCaptureSessionId BeginSequence(const ImageCaptureSequenceDesc &desc);
    static ImageCaptureSessionId CaptureOnce(CommandBuffer &cmd, Texture *texture,
                                             const ImageCaptureTextureDesc &texture_desc,
                                             const ImageCaptureSequenceDesc &sequence_desc, u64 source_frame_id = kInvalidRenderingFrameId,
                                             EImageCaptureFrameDomain source_domain = EImageCaptureFrameDomain::kSubmissionFrame);
    static bool TryCapture(ImageCaptureSessionId session_id, CommandBuffer &cmd, Texture *texture,
                           const ImageCaptureTextureDesc &texture_desc, u64 source_frame_id = kInvalidRenderingFrameId,
                           EImageCaptureFrameDomain source_domain = EImageCaptureFrameDomain::kSubmissionFrame);
    static void Cancel(ImageCaptureSessionId session_id);
    // Memory-only sessions remain queryable until explicitly released; cleanup waits for all readbacks and background jobs.
    static void ReleaseMemorySession(ImageCaptureSessionId session_id);
    // Owners may retire file or memory session metadata after copying status; cleanup still waits for readbacks and encoders.
    static void ReleaseSession(ImageCaptureSessionId session_id);
    static ImageCaptureStatus GetStatus(ImageCaptureSessionId session_id);
    static void Tick();
    static void Shutdown();

    // Backend entry points. They carry no graphics API types and are used by the DX12 command processor.
    static bool PrepareReadback(ImageCaptureSessionId session_id, ImageCaptureReadbackId readback_id, u64 byte_size);
    static void CompleteReadback(ImageCaptureReadbackData &&data);
    static void FailReadback(ImageCaptureSessionId session_id, ImageCaptureReadbackId readback_id, String error);
    static void ReportError(ImageCaptureSessionId session_id, String error);
};
} // namespace Ailu::Render
