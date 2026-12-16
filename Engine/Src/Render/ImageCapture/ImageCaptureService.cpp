#include <chrono>
#include <optional>
#include <Ext/rapidjson/inc/ostreamwrapper.h>
#include <Ext/rapidjson/inc/writer.h>
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Texture.h"

#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/DdsCaptureEncoder.h"
#include "Render/ImageCapture/PngCaptureEncoder.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <format>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace Ailu::Render
{
namespace
{
constexpr u32 kMaxTargetWaitFrames = 300u;

struct ManifestFrame
{
    u32 _capture_index = 0u;
    u64 _engine_frame_index = 0u;
    String _file;
    std::optional<ImageCaptureViewState> _view_state;
};

struct CaptureSession
{
    ImageCaptureSequenceDesc _desc;
    ImageCaptureStatus _status;
    WString _output_directory;
    WString _manifest_path;
    bool _has_sequence_start_frame = false;
    u64 _sequence_start_frame = 0u;
    bool _has_attempted_frame = false;
    u64 _last_attempted_frame = 0u;
    bool _has_seen_target = false;
    u64 _last_seen_target_progress = 0u;
    bool _has_frame_domain = false;
    EImageCaptureFrameDomain _frame_domain = EImageCaptureFrameDomain::kSubmissionFrame;
    bool _has_checked_wait_frame = false;
    u64 _last_checked_wait_frame = 0u;
    u32 _target_wait_frames = 0u;
    bool _has_source_signature = false;
    ImageCaptureSourceSignature _source_signature;
    std::unordered_map<ImageCaptureReadbackId, u64> _in_flight;
    Vector<ManifestFrame> _frames;
    Vector<std::future<void>> _encoding_jobs;
    bool _release_requested = false;
};

struct ManifestSnapshot
{
    bool _has_frame_domain = false;
    EImageCaptureFrameDomain _frame_domain = EImageCaptureFrameDomain::kSubmissionFrame;
    ImageCaptureSequenceDesc _desc;
    ImageCaptureStatus _status;
    bool _has_source_signature = false;
    ImageCaptureSourceSignature _source_signature;
    Vector<ManifestFrame> _frames;
};

std::mutex s_mutex;
std::mutex s_manifest_mutex;
std::mutex s_encoding_mutex;
std::unordered_map<ImageCaptureSessionId, std::unique_ptr<CaptureSession>> s_sessions;
ImageCaptureSessionId s_next_session_id = 1u;
ImageCaptureReadbackId s_next_readback_id = 1u;
bool s_shutdown = false;

const char *OutputFormatName(EImageCaptureOutputFormat format)
{
    switch (format)
    {
    case EImageCaptureOutputFormat::kDdsNative: return "dds_native";
    case EImageCaptureOutputFormat::kPng: return "png";
    case EImageCaptureOutputFormat::kHdr: return "hdr";
    default: return "unknown";
    }
}

const char *StateName(EImageCaptureState state)
{
    switch (state)
    {
    case EImageCaptureState::kPending: return "pending";
    case EImageCaptureState::kCapturing: return "capturing";
    case EImageCaptureState::kFinalizing: return "finalizing";
    case EImageCaptureState::kCompleted: return "completed";
    case EImageCaptureState::kCancelled: return "cancelled";
    case EImageCaptureState::kFailed: return "failed";
    default: return "unknown";
    }
}

ImageCaptureSourceSignature GetSourceSignature(Texture *texture)
{
    ImageCaptureSourceSignature signature;
    if (texture == nullptr)
        return signature;

    signature._format = texture->PixelFormat();
    signature._dimension = texture->Dimension();
    signature._width = texture->Width();
    signature._height = texture->Height();
    signature._mip_count = std::max<u32>(1u, texture->MipmapLevel());
    if (const auto *texture_3d = dynamic_cast<const Texture3D *>(texture); texture_3d != nullptr)
        signature._depth = std::max<u32>(1u, texture_3d->Depth());
    if (const auto *render_texture = dynamic_cast<const RenderTexture *>(texture); render_texture != nullptr)
    {
        const u32 slice_count = render_texture->ArraySlice();
        if (signature._dimension == ETextureDimension::kTex2DArray)
            signature._array_size = std::max<u32>(1u, slice_count);
        else if (signature._dimension == ETextureDimension::kCubeArray)
            signature._array_size = std::max<u32>(1u, slice_count);
    }
    return signature;
}

void SetFailedLocked(CaptureSession &session, String error)
{
    if (session._status._state == EImageCaptureState::kCancelled)
        return;
    session._status._state = EImageCaptureState::kFailed;
    session._status._error = std::move(error);
}

void ReleaseReadbackLocked(CaptureSession &session, ImageCaptureReadbackId readback_id)
{
    if (auto in_flight = session._in_flight.find(readback_id); in_flight != session._in_flight.end())
    {
        session._status._in_flight_bytes -= in_flight->second;
        session._in_flight.erase(in_flight);
        session._status._in_flight_count = static_cast<u32>(session._in_flight.size());
    }
}

void ReleaseReadback(ImageCaptureSessionId session_id, ImageCaptureReadbackId readback_id)
{
    std::lock_guard lock(s_mutex);
    if (auto iter = s_sessions.find(session_id); iter != s_sessions.end())
        ReleaseReadbackLocked(*iter->second, readback_id);
}

bool WriteManifest(const WString &path, const ManifestSnapshot &session)
{
    try
    {
        std::ofstream output(std::filesystem::path(path), std::ios::binary | std::ios::trunc);
        if (!output)
            return false;

        const auto &source = session._has_source_signature ? session._source_signature : ImageCaptureSourceSignature{};
        rapidjson::OStreamWrapper stream(output);
        rapidjson::Writer<rapidjson::OStreamWrapper> writer(stream);
        writer.StartObject();
        writer.Key("state"); writer.String(StateName(session._status._state));
        writer.Key("output_format"); writer.String(OutputFormatName(session._desc._output_format));
        writer.Key("tone_map_hdr"); writer.Bool(session._desc._tone_map_hdr);
        writer.Key("engine_frame_domain");
        writer.String(!session._has_frame_domain ? "unassigned" :
            (session._frame_domain == EImageCaptureFrameDomain::kSubmissionFrame ? "submission_frame" : "legacy_backend_progress"));
        writer.Key("frame_count"); writer.Uint(session._desc._frame_count);
        writer.Key("frame_interval"); writer.Uint(session._desc._frame_interval);
        writer.Key("width"); writer.Uint(source._width);
        writer.Key("height"); writer.Uint(source._height);
        writer.Key("format"); writer.Uint(static_cast<u32>(source._format));
        writer.Key("mip_count"); writer.Uint(source._mip_count);
        writer.Key("array_size"); writer.Uint(source._array_size);
        writer.Key("frames"); writer.StartArray();
        for (const auto &frame : session._frames)
        {
            writer.StartObject();
            writer.Key("capture_index"); writer.Uint64(frame._capture_index);
            writer.Key("engine_frame"); writer.Uint64(frame._engine_frame_index);
            writer.Key("file"); writer.String(frame._file.data(), static_cast<rapidjson::SizeType>(frame._file.size()));
            writer.Key("view_state");
            if (frame._view_state)
            {
                const auto &view = *frame._view_state;
                writer.StartObject();
                writer.Key("view_id"); writer.Uint64(view._view_id);
                writer.Key("camera_id"); writer.Uint64(view._camera_id);
                const auto write_values = [&writer](const char *name, const auto &values)
                {
                    writer.Key(name);
                    writer.StartArray();
                    for (const f32 value : values)
                        writer.Double(value);
                    writer.EndArray();
                };
                write_values("position", view._position);
                write_values("vp_stable", view._vp_stable);
                write_values("vp_render", view._vp_render);
                write_values("projection_stable", view._projection_stable);
                writer.EndObject();
            }
            else
                writer.Null();
            writer.EndObject();
        }
        writer.EndArray();
        writer.Key("error"); writer.String(session._status._error.data(), static_cast<rapidjson::SizeType>(session._status._error.size()));
        writer.EndObject();
        stream.Flush();
        return output.good();
    }
    catch (const std::exception &)
    {
        return false;
    }
}

bool WriteManifestForSession(ImageCaptureSessionId session_id)
{
    std::lock_guard manifest_lock(s_manifest_mutex);
    WString manifest_path;
    ManifestSnapshot snapshot;
    {
        std::lock_guard lock(s_mutex);
        auto iter = s_sessions.find(session_id);
        if (iter == s_sessions.end())
            return false;
        const CaptureSession &session = *iter->second;
        manifest_path = session._manifest_path;
        snapshot._has_frame_domain = session._has_frame_domain;
        snapshot._frame_domain = session._frame_domain;
        snapshot._desc = session._desc;
        snapshot._status = session._status;
        snapshot._has_source_signature = session._has_source_signature;
        snapshot._source_signature = session._source_signature;
        snapshot._frames = session._frames;
    }
    return WriteManifest(manifest_path, snapshot);
}

bool BuildCpuImage(const ImageCaptureReadbackData &data, ImageCaptureCpuImage &image, String &error)
{
    if (!data._success)
    {
        error = data._error.empty() ? "GPU readback failed" : data._error;
        return false;
    }
    if (data._sub_resources.empty() || data._source._format == EALGFormat::kALGFormatUNKOWN)
    {
        error = "GPU readback returned no subresources";
        return false;
    }

    image._format = data._source._format;
    image._dimension = data._source._dimension;
    image._width = data._sub_resources.front()._width;
    image._height = data._sub_resources.front()._height;
    image._depth = data._sub_resources.front()._depth;
    image._mip_count = std::max<u32>(1u, data._captured_mip_count);
    image._array_size = std::max<u32>(1u, data._captured_array_size);

    image._owned_data.reserve(data._sub_resources.size());
    image._sub_resources.reserve(data._sub_resources.size());
    for (const auto &source: data._sub_resources)
    {
        if (source._row_pitch == 0u || source._row_size == 0u || source._row_count == 0u || source._slice_pitch == 0u || source._depth == 0u || source._row_size > source._row_pitch)
        {
            error = "GPU readback returned an invalid footprint";
            return false;
        }

        const u64 last_row_end = static_cast<u64>(source._row_pitch) * (source._row_count - 1u) + source._row_size;
        // GetCopyableFootprints excludes unused padding after the final row of the final slice.
        const u64 source_size = static_cast<u64>(source._slice_pitch) * (source._depth - 1u) + last_row_end;
        if (source._offset > data._data.size() || source_size > data._data.size() - source._offset ||
            last_row_end > source._slice_pitch ||
            source._row_size > std::numeric_limits<u32>::max())
        {
            error = "GPU readback footprint exceeds mapped data";
            return false;
        }

        const u64 compact_size = static_cast<u64>(source._row_size) * source._row_count * source._depth;
        auto &destination = image._owned_data.emplace_back();
        destination.resize(static_cast<size_t>(compact_size));
        for (u32 depth = 0u; depth < source._depth; ++depth)
        {
            for (u32 row = 0u; row < source._row_count; ++row)
            {
                const u64 source_offset = source._offset + static_cast<u64>(depth) * source._slice_pitch +
                                           static_cast<u64>(row) * source._row_pitch;
                const u64 destination_offset = (static_cast<u64>(depth) * source._row_count + row) * source._row_size;
                if (source_offset + source._row_size > data._data.size())
                {
                    error = "GPU readback row exceeds mapped data";
                    return false;
                }
                memcpy(destination.data() + destination_offset, data._data.data() + source_offset,
                       static_cast<size_t>(source._row_size));
            }
        }

        ImageCaptureCpuSubresource &subresource = image._sub_resources.emplace_back();
        subresource._data = destination.data();
        subresource._data_size = compact_size;
        subresource._row_pitch = static_cast<u32>(source._row_size);
        subresource._slice_pitch = static_cast<u32>(source._row_size * source._row_count);
        subresource._width = source._width;
        subresource._height = source._height;
        subresource._depth = source._depth;
        subresource._mip_level = source._mip_level;
        subresource._array_slice = source._array_slice;
    }
    return true;
}
} // namespace

ImageCaptureSessionId ImageCaptureService::BeginSequence(const ImageCaptureSequenceDesc &desc)
{
    ImageCaptureSessionId session_id = 0u;
    WString output_directory;
    bool unsupported_output_format = false;
    const WString root = desc._output_directory.empty() ? L"Saved/RenderCapture" : desc._output_directory;
    {
        std::lock_guard lock(s_mutex);
        if (s_shutdown)
            return 0u;

        session_id = s_next_session_id++;
        auto session = std::make_unique<CaptureSession>();
        session->_desc = desc;
        session->_desc._frame_count = std::max<u32>(1u, desc._frame_count);
        session->_desc._frame_interval = std::max<u32>(1u, desc._frame_interval);
        session->_desc._max_in_flight_bytes = desc._max_in_flight_bytes == 0u ?
            512ull * 1024ull * 1024ull : desc._max_in_flight_bytes;
        if (session->_desc._file_prefix.empty())
            session->_desc._file_prefix = "capture";
        session->_status._session_id = session_id;
        session->_status._state = EImageCaptureState::kPending;
        session->_status._requested_frame_count = session->_desc._frame_count;
        if (desc._memory_sink)
            session->_desc._write_manifest = false;
        else
        {
            session->_output_directory = std::filesystem::path(root) / std::format(L"session_{}", session_id);
            session->_manifest_path = std::filesystem::path(session->_output_directory) / L"capture.json";
        }
        output_directory = session->_output_directory;
        unsupported_output_format = !desc._memory_sink && session->_desc._output_format != EImageCaptureOutputFormat::kDdsNative &&
                                    session->_desc._output_format != EImageCaptureOutputFormat::kPng;
        s_sessions.emplace(session_id, std::move(session));
    }

    try
    {
        if (!desc._memory_sink)
            std::filesystem::create_directories(std::filesystem::path(output_directory));
    }
    catch (const std::exception &exception)
    {
        ReportError(session_id, std::format("filesystem create failed: {}", exception.what()));
    }
    if (unsupported_output_format)
        ReportError(session_id, "Unsupported capture output format (only DDS and PNG are implemented)");

    const auto status = GetStatus(session_id);
    LOG_INFO("[ImageCapture] Session {} started: {} frames, interval {}", session_id,
             status._requested_frame_count, desc._frame_interval == 0u ? 1u : desc._frame_interval);
    return session_id;
}

ImageCaptureSessionId ImageCaptureService::CaptureOnce(CommandBuffer &cmd, Texture *texture,
                                                       const ImageCaptureTextureDesc &texture_desc,
                                                       const ImageCaptureSequenceDesc &sequence_desc, u64 source_frame_id,
                                                       EImageCaptureFrameDomain source_domain)
{
    ImageCaptureSequenceDesc desc = sequence_desc;
    desc._frame_count = 1u;
    desc._frame_interval = 1u;
    const ImageCaptureSessionId session_id = BeginSequence(desc);
    if (session_id != 0u)
        TryCapture(session_id, cmd, texture, texture_desc, source_frame_id, source_domain);
    return session_id;
}

bool ImageCaptureService::TryCapture(ImageCaptureSessionId session_id, CommandBuffer &cmd, Texture *texture,
                                     const ImageCaptureTextureDesc &texture_desc, u64 source_frame_id,
                                     EImageCaptureFrameDomain source_domain)
{
    std::lock_guard lock(s_mutex);
    auto session_iter = s_sessions.find(session_id);
    if (session_iter == s_sessions.end())
        return false;
    CaptureSession &session = *session_iter->second;
    if (session._status._state != EImageCaptureState::kPending &&
        session._status._state != EImageCaptureState::kCapturing)
        return false;
    if (texture == nullptr || !texture->NativeResource())
    {
        SetFailedLocked(session, "invalid texture");
        LOG_ERROR("[ImageCapture] Session {} failed: invalid texture", session_id);
        return false;
    }
    if (session._status._submitted_frame_count >= session._status._requested_frame_count)
    {
        session._status._state = EImageCaptureState::kFinalizing;
        return false;
    }

    const u64 backend_progress = GraphicsContext::Get().GetFrameCount();
    if (source_frame_id == kInvalidRenderingFrameId)
    {
        source_frame_id = cmd.SubmissionFrameId();
        source_domain = EImageCaptureFrameDomain::kSubmissionFrame;
        if (source_frame_id == kInvalidRenderingFrameId)
        {
            // Initialization and standalone asset previews have no admitted submission frame.
            source_frame_id = backend_progress;
            source_domain = EImageCaptureFrameDomain::kLegacyBackendProgress;
        }
    }
    if (session._has_frame_domain && session._frame_domain != source_domain)
    {
        SetFailedLocked(session, "Capture sequence cannot mix submission IDs and legacy backend progress");
        return false;
    }
    session._has_frame_domain = true;
    session._frame_domain = source_domain;
    const u64 engine_frame_index = source_frame_id;
    session._has_seen_target = true;
    session._last_seen_target_progress = backend_progress;
    session._target_wait_frames = 0u;
    if (session._has_attempted_frame && session._last_attempted_frame == engine_frame_index)
        return false;
    session._has_attempted_frame = true;
    session._last_attempted_frame = engine_frame_index;
    if (!session._has_sequence_start_frame)
    {
        session._has_sequence_start_frame = true;
        session._sequence_start_frame = engine_frame_index;
    }
    else if (engine_frame_index < session._sequence_start_frame ||
             engine_frame_index - session._sequence_start_frame < session._desc._frame_interval ||
             (engine_frame_index - session._sequence_start_frame) % session._desc._frame_interval != 0u)
    {
        return false;
    }

    const ImageCaptureSourceSignature source = GetSourceSignature(texture);
    if (source._format == EALGFormat::kALGFormatUNKOWN || source._width == 0u || source._height == 0u)
    {
        SetFailedLocked(session, "unsupported or invalid texture descriptor");
        LOG_ERROR("[ImageCapture] Session {} failed: unsupported or invalid texture descriptor", session_id);
        return false;
    }

    const u32 capture_index = session._status._submitted_frame_count++;
    const ImageCaptureReadbackId readback_id = s_next_readback_id++;
    const ImageCaptureReadbackCallback callback = [session_id, readback_id, view_state = texture_desc._view_state](ImageCaptureReadbackData &&data)
    {
        data._session_id = session_id;
        data._readback_id = readback_id;
        data._view_state = view_state;
        // JobSystem waiters may execute readback callbacks while building a frame. Keep encoding and file I/O off that queue.
        std::lock_guard encoding_lock(s_encoding_mutex);
        CaptureSession *session = nullptr;
        {
            std::lock_guard lock(s_mutex);
            const auto iter = s_sessions.find(session_id);
            if (iter == s_sessions.end()) return;
            session = iter->second.get();
            if (s_shutdown || session->_status._state == EImageCaptureState::kCancelled || session->_status._state == EImageCaptureState::kFailed)
            {
                ReleaseReadbackLocked(*session, readback_id);
                return;
            }
        }
        // Only registration/shutdown touch these futures. Do not hold s_mutex across a potentially full background queue.
        std::erase_if(session->_encoding_jobs, [](auto &job) { return job.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
        try
        {
            // Reserve tracking storage before publishing work so allocation failure cannot orphan an encoder.
            session->_encoding_jobs.emplace_back();
            session->_encoding_jobs.back() = Core::ThreadPool::Get().Enqueue("ImageCapture.Encode", [data = std::move(data), session_id, readback_id]() mutable
            {
                try { ImageCaptureService::CompleteReadback(std::move(data)); }
                catch (const std::exception &error) { ImageCaptureService::FailReadback(session_id, readback_id, error.what()); }
                catch (...) { ImageCaptureService::FailReadback(session_id, readback_id, "image encoding task failed"); }
            });
        }
        catch (const std::exception &error)
        {
            if (!session->_encoding_jobs.empty() && !session->_encoding_jobs.back().valid()) session->_encoding_jobs.pop_back();
            std::lock_guard lock(s_mutex);
            ReleaseReadbackLocked(*session, readback_id);
            SetFailedLocked(*session, std::format("image encoding queue failed: {}", error.what()));
        }
    };
    if (!cmd.ReadbackTextureInternal(texture, texture_desc, session_id, readback_id, capture_index,
                                     engine_frame_index, callback))
    {
        SetFailedLocked(session, "readback command allocation failed");
        LOG_ERROR("[ImageCapture] Session {} failed: readback command allocation failed", session_id);
        return false;
    }
    session._status._state = EImageCaptureState::kCapturing;
    return true;
}

void ImageCaptureService::Cancel(ImageCaptureSessionId session_id)
{
    std::lock_guard lock(s_mutex);
    if (auto iter = s_sessions.find(session_id); iter != s_sessions.end())
    {
        if (iter->second->_status._state == EImageCaptureState::kCompleted ||
            iter->second->_status._state == EImageCaptureState::kFailed ||
            iter->second->_status._state == EImageCaptureState::kCancelled)
            return;
        iter->second->_status._state = EImageCaptureState::kCancelled;
        LOG_INFO("[ImageCapture] Session {} cancelled", session_id);
    }
}

ImageCaptureStatus ImageCaptureService::GetStatus(ImageCaptureSessionId session_id)
{
    std::lock_guard lock(s_mutex);
    if (auto iter = s_sessions.find(session_id); iter != s_sessions.end())
        return iter->second->_status;

    ImageCaptureStatus status;
    status._session_id = session_id;
    status._state = EImageCaptureState::kFailed;
    status._error = "invalid session";
    return status;
}

void ImageCaptureService::ReleaseMemorySession(ImageCaptureSessionId session_id)
{
    std::lock_guard lock(s_mutex);
    if (const auto iter = s_sessions.find(session_id); iter != s_sessions.end() && iter->second->_desc._memory_sink)
        iter->second->_release_requested = true;
}

void ImageCaptureService::ReleaseSession(ImageCaptureSessionId session_id)
{
    std::lock_guard lock(s_mutex);
    if (const auto iter = s_sessions.find(session_id); iter != s_sessions.end())
        iter->second->_release_requested = true;
}

void ImageCaptureService::Tick()
{
    // Readback callback registration borrows a session under this lock while adding its future.
    std::lock_guard encoding_lock(s_encoding_mutex);
    std::lock_guard lock(s_mutex);
    const u64 backend_progress = GraphicsContext::Get().GetFrameCount();
    for (auto &[session_id, session]: s_sessions)
    {
        if ((session->_status._state == EImageCaptureState::kPending ||
             session->_status._state == EImageCaptureState::kCapturing) &&
            (!session->_has_checked_wait_frame || session->_last_checked_wait_frame != backend_progress))
        {
            session->_has_checked_wait_frame = true;
            session->_last_checked_wait_frame = backend_progress;
            if (!session->_has_seen_target || session->_last_seen_target_progress != backend_progress)
                ++session->_target_wait_frames;
            else
                session->_target_wait_frames = 0u;
            if (session->_target_wait_frames >= kMaxTargetWaitFrames)
            {
                SetFailedLocked(*session, "Capture target was not found for 300 frames");
                LOG_ERROR("[ImageCapture] Session {} failed: target was not found for 300 frames", session_id);
            }
        }
        if (session->_status._state == EImageCaptureState::kCapturing &&
            session->_status._submitted_frame_count >= session->_status._requested_frame_count)
            session->_status._state = EImageCaptureState::kFinalizing;
        if (session->_status._state == EImageCaptureState::kFinalizing && session->_in_flight.empty() &&
            session->_status._completed_frame_count == session->_status._requested_frame_count)
        {
            session->_status._state = EImageCaptureState::kCompleted;
            LOG_INFO("[ImageCapture] Session {} completed", session_id);
        }
    }
    std::erase_if(s_sessions, [](const auto &entry)
    {
        const auto &session = *entry.second;
        const auto state = session._status._state;
        const bool terminal = state == EImageCaptureState::kCompleted || state == EImageCaptureState::kCancelled ||
            state == EImageCaptureState::kFailed;
        if (!session._release_requested || !terminal || !session._in_flight.empty())
            return false;
        return std::all_of(session._encoding_jobs.begin(), session._encoding_jobs.end(), [](const auto &job)
        {
            return job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        });
    });
}

void ImageCaptureService::Shutdown()
{
    Vector<std::future<void>> encoding_jobs;
    {
        std::lock_guard encoding_lock(s_encoding_mutex);
        std::lock_guard lock(s_mutex);
        if (s_shutdown) return;
        s_shutdown = true;
        for (auto &[session_id, session]: s_sessions)
        {
            if (session->_status._state != EImageCaptureState::kCompleted && session->_status._state != EImageCaptureState::kFailed)
                session->_status._state = EImageCaptureState::kCancelled;
            for (auto &job : session->_encoding_jobs) encoding_jobs.emplace_back(std::move(job));
            (void)session_id;
        }
    }
    // EngineRuntime drains GPU/JobSystem callbacks first; the existing background pool still outlives this service.
    // Release the session lock while encoders finish their status/manifest updates.
    for (auto &job : encoding_jobs)
    {
        try { job.get(); }
        catch (const std::exception &error) { LOG_ERROR("Image capture encoding failed during shutdown: {}", error.what()); }
        catch (...) { LOG_ERROR("Image capture encoding failed during shutdown"); }
    }
    std::lock_guard lock(s_mutex);
    s_sessions.clear();
}

bool ImageCaptureService::PrepareReadback(ImageCaptureSessionId session_id, ImageCaptureReadbackId readback_id,
                                          u64 byte_size)
{
    std::lock_guard lock(s_mutex);
    auto iter = s_sessions.find(session_id);
    if (iter == s_sessions.end() || byte_size == 0u)
        return false;
    CaptureSession &session = *iter->second;
    if (session._in_flight.contains(readback_id))
        return true;
    if (session._status._state == EImageCaptureState::kFailed ||
        session._status._state == EImageCaptureState::kCancelled ||
        session._status._state == EImageCaptureState::kCompleted)
        return false;
    if (session._status._in_flight_bytes > session._desc._max_in_flight_bytes ||
        byte_size > session._desc._max_in_flight_bytes - session._status._in_flight_bytes)
    {
        SetFailedLocked(session, "Image capture readback budget exceeded");
        LOG_ERROR("[ImageCapture] Session {} failed: readback budget exceeded", session_id);
        return false;
    }
    session._in_flight.emplace(readback_id, byte_size);
    session._status._in_flight_count = static_cast<u32>(session._in_flight.size());
    session._status._in_flight_bytes += byte_size;
    return true;
}

void ImageCaptureService::FailReadback(ImageCaptureSessionId session_id, ImageCaptureReadbackId readback_id,
                                       String error)
{
    std::lock_guard lock(s_mutex);
    if (auto iter = s_sessions.find(session_id); iter != s_sessions.end())
    {
        auto &session = *iter->second;
        ReleaseReadbackLocked(session, readback_id);
        SetFailedLocked(session, std::move(error));
    }
}

void ImageCaptureService::ReportError(ImageCaptureSessionId session_id, String error)
{
    std::lock_guard lock(s_mutex);
    if (auto iter = s_sessions.find(session_id); iter != s_sessions.end())
    {
        SetFailedLocked(*iter->second, std::move(error));
        LOG_ERROR("[ImageCapture] Session {} failed: {}", session_id, iter->second->_status._error);
    }
}

void ImageCaptureService::CompleteReadback(ImageCaptureReadbackData &&data)
{
    ImageCaptureSequenceDesc desc;
    WString output_directory;
    bool should_encode = false;
    {
        std::lock_guard lock(s_mutex);
        auto iter = s_sessions.find(data._session_id);
        if (iter == s_sessions.end())
            return;
        CaptureSession &session = *iter->second;
        if (session._status._state == EImageCaptureState::kCancelled ||
            session._status._state == EImageCaptureState::kFailed)
        {
            ReleaseReadbackLocked(session, data._readback_id);
            return;
        }
        if (!data._success)
        {
            ReleaseReadbackLocked(session, data._readback_id);
            SetFailedLocked(session, data._error.empty() ? "GPU readback failed" : data._error);
            return;
        }
        if (session._has_source_signature && session._source_signature != data._source)
        {
            ReleaseReadbackLocked(session, data._readback_id);
            SetFailedLocked(session, "source descriptor changed during capture");
            LOG_ERROR("[ImageCapture] Session {} failed: source descriptor changed during capture", data._session_id);
            return;
        }
        if (!session._has_source_signature)
        {
            session._has_source_signature = true;
            session._source_signature = data._source;
        }
        desc = session._desc;
        output_directory = session._output_directory;
        should_encode = true;
    }

    if (!should_encode)
        return;

    ImageCaptureCpuImage image;
    String error;
    if (!BuildCpuImage(data, image, error))
    {
        ReportError(data._session_id, std::move(error));
        ReleaseReadback(data._session_id, data._readback_id);
        return;
    }

    const bool want_png = desc._output_format == EImageCaptureOutputFormat::kPng;
    const String extension = want_png ? ".png" : ".dds";
    const String file_name = std::format("{}_{:04}{}", desc._file_prefix, data._capture_index, extension);
    const WString file_path = std::filesystem::path(output_directory) / file_name;
    Ref<const ImageCaptureCpuImage> memory_image;
    if (desc._memory_sink)
        memory_image = MakeRef<const ImageCaptureCpuImage>(std::move(image));
    else
    {
        DdsCaptureEncoder dds_encoder;
        PngCaptureEncoder png_encoder(desc._tone_map_hdr);
        ImageCaptureEncoder &encoder = want_png ? static_cast<ImageCaptureEncoder &>(png_encoder)
                                                 : static_cast<ImageCaptureEncoder &>(dds_encoder);
        if (!encoder.Encode(image, file_path, error))
        {
            ReportError(data._session_id, std::format("{} encode failed: {}", want_png ? "PNG" : "DDS", error));
            ReleaseReadback(data._session_id, data._readback_id);
            return;
        }
    }

    bool write_manifest = false;
    {
        std::lock_guard lock(s_mutex);
        auto iter = s_sessions.find(data._session_id);
        if (iter == s_sessions.end())
            return;
        CaptureSession &session = *iter->second;
        if (session._status._state == EImageCaptureState::kCancelled ||
            session._status._state == EImageCaptureState::kFailed)
        {
            ReleaseReadbackLocked(session, data._readback_id);
            return;
        }
        session._status._completed_frame_count++;
        if (!desc._memory_sink)
            session._frames.push_back({data._capture_index, data._engine_frame_index, file_name, data._view_state});
        write_manifest = desc._write_manifest;
        ReleaseReadbackLocked(session, data._readback_id);
        if (session._status._state == EImageCaptureState::kCapturing &&
            session._status._submitted_frame_count >= session._status._requested_frame_count)
            session._status._state = EImageCaptureState::kFinalizing;
        if (session._status._state == EImageCaptureState::kFinalizing && session._in_flight.empty() &&
            session._status._completed_frame_count == session._status._requested_frame_count)
        {
            session._status._state = EImageCaptureState::kCompleted;
            LOG_INFO("[ImageCapture] Session {} completed", data._session_id);
        }
    }
    if (desc._memory_sink)
    {
        desc._memory_sink(std::move(memory_image), data._engine_frame_index);
        return;
    }
    if (write_manifest && !WriteManifestForSession(data._session_id))
    {
        ReportError(data._session_id, "filesystem write failed for capture manifest");
        return;
    }
    LOG_INFO("[ImageCapture] Session {} frame {} saved: {}", data._session_id, data._capture_index, file_name);
}
} // namespace Ailu::Render
