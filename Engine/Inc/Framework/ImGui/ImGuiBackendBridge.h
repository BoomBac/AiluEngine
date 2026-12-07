#pragma once
#include "Framework/Core/CoreMinimal.h"

struct ImDrawData;

namespace Ailu::Render
{
    class RHICommandBuffer;
    struct ImGuiBackendOwner;
    struct ImGuiBackendSnapshot;

    // Owner creation, capture and device maintenance are Main-only. Render consumes snapshot-owned draw data.
    AILU_API Ref<ImGuiBackendOwner> CurrentImGuiBackendOwner();
    AILU_API u64 ImGuiBackendOutstandingSnapshotCount(const Ref<ImGuiBackendOwner> &owner);
    AILU_API Ref<ImGuiBackendOwner> CreateImGuiBackendOwner();
    AILU_API Ref<ImGuiBackendSnapshot> CaptureImGuiBackendSnapshot(const Ref<ImGuiBackendOwner> &owner);
    AILU_API void RenderImGuiBackendSnapshot(RHICommandBuffer *cmd, ImDrawData *draw_data, const Ref<ImGuiBackendSnapshot> &snapshot);
    AILU_API void EnsureImGuiBackendDeviceObjects();
}
