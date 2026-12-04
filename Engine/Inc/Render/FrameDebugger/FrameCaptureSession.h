#pragma once

#include "FrameCaptureTypes.h"
#include "FrameCapture.h"
#include "FrameCaptureReason.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/Containers/Vector.h"
#include <atomic>
#include <mutex>
#include <utility>

namespace Ailu::Render::FrameDebugger
{
class FrameCaptureWriter;

class FrameCaptureSession final
{
    friend class FrameCaptureService;
    friend class FrameCaptureFinalizer;
    friend class CapturedTextureCapture;

public:
    explicit FrameCaptureSession(const FrameCaptureOptions &options);
    ~FrameCaptureSession();

    // Publication is synchronized; each returned writer is exclusively mutated by one recording group.
    FrameCaptureWriter *CreateWriter(u32 submission_index, StringView command_buffer_name);
    bool TryReserveCaptureMemory(u64 size);
    Ref<const RDG::RenderGraphDebugSnapshot> CaptureGraphSnapshot(const RDG::RenderGraphDebugSnapshot &snapshot);

    u64 FrameIndex() const { return _frame_index; }
    u32 CaptureRevision() const { return _capture_revision; }
    const FrameCaptureOptions &Options() const { return _options; }
    bool IsTruncated() const { return _is_truncated.load(std::memory_order_acquire); }
    u64 ArenaUsedSize() const { return _reserved_size.load(std::memory_order_relaxed); }

private:
    FrameCaptureOptions _options;
    u64 _frame_index = 0u;
    u32 _capture_revision = 0u;
    Vector<Ref<CapturedTextureImageSlot>> _captured_images;
    CapturedImageStatistics _image_statistics;
    Vector<bool> _texture_selection_matched;
    Vector<std::pair<u64, u32>> _image_execution_counts;
    FrameCaptureArena _arena;
    CaptureStringTable _global_strings;
    CaptureObjectTable _global_objects;
    Vector<Scope<FrameCaptureWriter>> _writers;
    Vector<Ref<const RDG::RenderGraphDebugSnapshot>> _graphs;
    std::atomic<u32> _next_chunk_index{0u};
    std::atomic<u64> _reserved_size{0u};
    std::atomic<bool> _is_truncated{false};
    std::mutex _chunk_mutex;

    void SetFrameIndex(u64 index) { _frame_index = index; }
};

} // namespace Ailu::Render::FrameDebugger
