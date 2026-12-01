#include "Render/FrameDebugger/FrameCaptureSession.h"
#include "Render/FrameDebugger/FrameCaptureWriter.h"
#include <algorithm>

namespace Ailu::Render::FrameDebugger
{
FrameCaptureSession::FrameCaptureSession(const FrameCaptureOptions &options)
    : _options(options)
    , _arena(options._memory_budget)
{
    _writers.reserve(32);
    if (_options._output_mode != EFrameCaptureOutputMode::kMetadataOnly && _options._output_mode != EFrameCaptureOutputMode::kFullFrame)
    {
        const auto count = std::min<size_t>(kMaxCapturedTextureSelections, _options._texture_selections.size());
        _texture_selection_matched.resize(count, false);
        _image_statistics._rejected_selection_count = static_cast<u32>(_options._texture_selections.size() - count);
        _image_statistics._is_partial = _image_statistics._rejected_selection_count != 0u;
    }
}

FrameCaptureSession::~FrameCaptureSession()
{
    _writers.clear();
}

FrameCaptureWriter *FrameCaptureSession::CreateWriter(u32 submission_index, StringView command_buffer_name)
{
    if (!TryReserveCaptureMemory(sizeof(FrameCaptureWriter)))
        return nullptr;
    auto writer = MakeScope<FrameCaptureWriter>(*this, submission_index, command_buffer_name);
    writer->Chunk()._chunk_index = _next_chunk_index.fetch_add(1u, std::memory_order_relaxed);
    FrameCaptureWriter *raw = writer.get();
    {
        std::lock_guard lock(_chunk_mutex);
        _writers.push_back(std::move(writer));
    }
    return raw;
}

bool FrameCaptureSession::TryReserveCaptureMemory(u64 size)
{
    u64 used_size = _reserved_size.load(std::memory_order_relaxed);
    while (used_size <= _options._memory_budget && size <= _options._memory_budget - used_size)
    {
        if (_reserved_size.compare_exchange_weak(used_size, used_size + size, std::memory_order_acq_rel,
                                                  std::memory_order_relaxed))
            return true;
    }
    _is_truncated.store(true, std::memory_order_release);
    return false;
}

Ref<const RDG::RenderGraphDebugSnapshot> FrameCaptureSession::CaptureGraphSnapshot(const RDG::RenderGraphDebugSnapshot &snapshot)
{
    if (snapshot._frame_index != _frame_index)
        return {};
    u64 size = sizeof(RDG::RenderGraphDebugSnapshot) + sizeof(Ref<const RDG::RenderGraphDebugSnapshot>);
    size += snapshot._camera_name.capacity() + snapshot._execution_status.capacity();
    size += snapshot._textures.capacity() * sizeof(RDG::RenderGraphTextureSnapshot);
    size += snapshot._resources.capacity() * sizeof(RDG::RenderGraphResourceSnapshot);
    size += snapshot._passes.capacity() * sizeof(RDG::RenderGraphPassSnapshot);
    size += snapshot._dependencies.capacity() * sizeof(RDG::RenderGraphDependencySnapshot);
    for (const auto &texture : snapshot._textures)
        size += texture._name.capacity();
    for (const auto &resource : snapshot._resources)
        size += resource._name.capacity() + resource._versions.capacity() * sizeof(RDG::RenderGraphResourceVersionSnapshot);
    for (const auto &pass : snapshot._passes)
    {
        size += pass._name.capacity() + pass._accesses.capacity() * sizeof(RDG::RenderGraphPassAccessSnapshot);
        for (const auto &access : pass._accesses)
            size += access._resource_name.capacity();
    }
    if (!TryReserveCaptureMemory(size))
        return {};
    auto owned_snapshot = MakeRef<const RDG::RenderGraphDebugSnapshot>(snapshot);
    std::lock_guard lock(_chunk_mutex);
    _graphs.push_back(owned_snapshot);
    return owned_snapshot;
}

} // namespace Ailu::Render::FrameDebugger
