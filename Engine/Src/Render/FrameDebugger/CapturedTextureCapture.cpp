#include "Render/FrameDebugger/CapturedTextureCapture.h"
#include "Render/FrameDebugger/FrameCaptureSession.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/CommandBuffer.h"
#include "Render/LegacyFormat.h"
#include <algorithm>

namespace Ailu::Render::FrameDebugger
{
    using namespace RDG;

    namespace
    {
        bool Reserve(u64 bytes, u64 budget, u64 &used)
        {
            if (used > budget || bytes > budget - used)
                return false;
            used += bytes;
            return true;
        }

        const RenderGraphPassSnapshot *FindPass(const RenderGraphDebugSnapshot &snapshot, u32 record)
        {
            const auto found = std::find_if(snapshot._passes.begin(), snapshot._passes.end(),
                [record](const auto &pass) { return pass._record_index == record; });
            return found == snapshot._passes.end() ? nullptr : &*found;
        }

        const RenderGraphPassAccessSnapshot *FindAccess(const RenderGraphPassSnapshot &pass, const CapturedTextureSelection &selection)
        {
            const auto found = std::find_if(pass._accesses.begin(), pass._accesses.end(), [&selection](const auto &access)
            {
                return access._access_index == selection._access_index && access._is_output == selection._is_output;
            });
            return found == pass._accesses.end() ? nullptr : &*found;
        }

        bool WithinRange(u32 base, u32 count, u32 declared_base, u32 declared_count)
        {
            return count != 0u && base >= declared_base && base - declared_base < declared_count && count <= declared_count - (base - declared_base);
        }

        void StartReadback(const Ref<CapturedTextureImageSlot> &slot, CommandBuffer &cmd, Texture *texture, ImageCaptureTextureDesc desc,
            const FrameCaptureOptions &options, u64 readback_budget)
        {
            const Weak<CapturedTextureImageSlot> weak_slot = slot;
            const bool thumbnail = options._output_mode == EFrameCaptureOutputMode::kOutputThumbnails;
            const u32 max_width = thumbnail ? options._thumbnail_width : 0u;
            const u32 max_height = thumbnail ? options._thumbnail_height : 0u;
            ImageCaptureSequenceDesc sequence;
            sequence._write_manifest = false;
            sequence._max_in_flight_bytes = readback_budget;
            sequence._memory_sink = [weak_slot, max_width, max_height](Ref<const ImageCaptureCpuImage> image, u64 frame_index)
            {
                const auto result_slot = weak_slot.lock();
                if (!result_slot)
                    return;
                const auto identity = result_slot->Snapshot()._identity;
                if (!image || image->_sub_resources.size() != 1u || frame_index != identity._frame_index)
                {
                    result_slot->Fail(ECapturedTextureStatus::kFailed, "Readback frame/subresource identity mismatch");
                    return;
                }
                const auto &subresource = image->_sub_resources.front();
                RHI::EPixelFormat format;
                if (subresource._mip_level != identity._mip_level || subresource._array_slice != identity._array_slice ||
                    RHI::ToPixelFormat(image->_format, format) != RHI::EFormatStatus::kSuccess)
                {
                    result_slot->Fail(ECapturedTextureStatus::kFailed, "Readback format/mip/slice identity mismatch");
                    return;
                }
                CapturedTextureRawImage raw;
                raw._format = format;
                raw._data = subresource._data;
                raw._data_size = subresource._data_size;
                raw._width = subresource._width;
                raw._height = subresource._height;
                raw._row_pitch = subresource._row_pitch;
                raw._depth = subresource._depth;
                raw._slice_pitch = subresource._slice_pitch;
                raw._is_volume = image->_dimension == ETextureDimension::kTex3D;
                if ((raw._is_volume && identity._array_slice != 0u) || (!raw._is_volume && raw._depth != 1u))
                {
                    result_slot->Fail(ECapturedTextureStatus::kFailed, "Readback volume/array-layer shape mismatch");
                    return;
                }
                Ref<const CapturedTexturePixels> pixels;
                String error;
                if (CapturedTextureImage::Convert(raw, max_width, max_height, pixels, error))
                    result_slot->Complete(std::move(pixels));
                else
                    result_slot->Fail(ECapturedTextureStatus::kUnsupported, std::move(error));
            };
            const auto session_id = ImageCaptureService::BeginSequence(sequence);
            if (session_id == 0u)
            {
                slot->Fail(ECapturedTextureStatus::kFailed, "Image capture transport is shutting down");
                return;
            }
            slot->SetTransport([weak_slot, session_id]()
            {
                const auto status = ImageCaptureService::GetStatus(session_id);
                if (const auto result_slot = weak_slot.lock())
                {
                    if (status._state == EImageCaptureState::kFailed)
                        result_slot->Fail(ECapturedTextureStatus::kFailed, status._error);
                    else if (status._state == EImageCaptureState::kCancelled)
                        result_slot->Fail(ECapturedTextureStatus::kCancelled, "Capture readback cancelled");
                }
            }, [session_id]()
            {
                // Native post-submit callbacks retain submitted buffers through their actual fence, even after cancellation.
                ImageCaptureService::Cancel(session_id);
                ImageCaptureService::ReleaseMemorySession(session_id);
            });
            if (!ImageCaptureService::TryCapture(session_id, cmd, texture, desc, slot->Snapshot()._identity._frame_index))
                slot->Fail(ECapturedTextureStatus::kFailed, "Capture command recording failed");
        }
    }

    void CapturedTextureCapture::PrepareGraph(FrameCaptureSession &session, const RenderGraphDebugSnapshot &snapshot)
    {
        if (session._options._output_mode == EFrameCaptureOutputMode::kMetadataOnly)
            return;
        const bool full_frame = session._options._output_mode == EFrameCaptureOutputMode::kFullFrame;
        const u32 image_limit = full_frame ? kMaxFullFrameTextureImages : kMaxCapturedTextureImages;
        u32 ordinal = 0u;
        if (!full_frame)
        {
            bool requested_view = false;
            for (u32 index = 0u; index < session._texture_selection_matched.size(); ++index)
                requested_view |= session._options._texture_selections[index]._view_id == snapshot._view_id;
            if (!requested_view)
                return;
            auto count = std::find_if(session._image_execution_counts.begin(), session._image_execution_counts.end(),
                [&snapshot](const auto &entry) { return entry.first == snapshot._view_id; });
            if (count == session._image_execution_counts.end())
                count = session._image_execution_counts.insert(session._image_execution_counts.end(), {snapshot._view_id, 0u});
            ordinal = count->second++;
        }
        const auto add_slot = [&session, image_limit](CapturedTextureIdentity identity)
        {
            if (session._captured_images.size() >= image_limit ||
                !session.TryReserveCaptureMemory(sizeof(CapturedTextureImageSlot) + sizeof(Ref<CapturedTextureImageSlot>) + 512u))
            {
                session._image_statistics._is_partial = true;
                ++session._image_statistics._rejected_selection_count;
                return Ref<CapturedTextureImageSlot>{};
            }
            auto slot = MakeRef<CapturedTextureImageSlot>(identity);
            session._captured_images.push_back(slot);
            return slot;
        };
        struct ReadOnlyImage
        {
            u32 _handle_id, _mip_level, _array_slice;
            Ref<CapturedTextureImageSlot> _source;
        };
        Vector<ReadOnlyImage> read_only_images;
        const auto prepare_selection = [&](const CapturedTextureSelection &selection)
        {
            CapturedTextureIdentity identity;
            identity._capture_revision = session._capture_revision;
            identity._frame_index = snapshot._frame_index;
            identity._view_id = snapshot._view_id;
            identity._graph_execution_id = snapshot._execution_id;
            identity._pass_record_index = selection._pass_record_index;
            identity._access_index = selection._access_index;
            identity._is_output = selection._is_output;
            identity._mip_level = selection._mip_level;
            identity._array_slice = selection._array_slice;
            const auto reject = [&session, &add_slot, &identity](ECapturedTextureStatus status, String message)
            {
                session._image_statistics._is_partial = true;
                if (auto slot = add_slot(identity)) slot->Fail(status, std::move(message));
            };
            if (snapshot._execution_status != "Executed")
            {
                reject(ECapturedTextureStatus::kFailed, snapshot._execution_status);
                return;
            }
            const auto *pass = FindPass(snapshot, selection._pass_record_index);
            const auto *access = pass ? FindAccess(*pass, selection) : nullptr;
            if (!pass || !access || (!selection._expected_pass_name.empty() && pass->_name != selection._expected_pass_name) ||
                (!selection._expected_resource_name.empty() && access->_resource_name != selection._expected_resource_name))
            {
                reject(ECapturedTextureStatus::kNotFound, "Selected pass/access changed before the captured frame");
                return;
            }
            identity._resource_handle = access->_handle;
            if (!access->_is_texture || pass->_is_debugger_internal)
            {
                reject(ECapturedTextureStatus::kUnsupported, "Only explicit application texture accesses can be captured");
                return;
            }
            if (access->_is_output && access->_access._store == Render::ELoadStoreAction::kNotCare)
            {
                reject(ECapturedTextureStatus::kDiscarded, "Selected output declares Discard/NotCare store");
                return;
            }
            if (!access->_is_output && !access->_is_imported && !access->_has_producer)
            {
                reject(ECapturedTextureStatus::kUninitialized, "Selected input has no producer or imported initial value");
                return;
            }
            const auto texture = std::find_if(snapshot._textures.begin(), snapshot._textures.end(), [&identity](const auto &entry)
            {
                return entry._handle._id == identity._resource_handle._id;
            });
            if (texture == snapshot._textures.end() || !texture->_has_physical_desc)
            {
                reject(ECapturedTextureStatus::kUnsupported, "Physical texture description unavailable");
                return;
            }
            const auto &desc = texture->_physical_desc;
            const bool is_volume = desc._dimension == RHI::ETextureDimension::k3D;
            if ((desc._dimension != RHI::ETextureDimension::k2D && !is_volume) || desc._sample_count != 1u ||
                !CapturedTextureImage::SupportsFormat(desc._format) || (is_volume && !CapturedTextureImage::SupportsVolumeFormat(desc._format)))
            {
                reject(ECapturedTextureStatus::kUnsupported, "Capture needs a supported single-sample 2D/array or uncompressed 3D color format; "
                    "MSAA, 3D depth/BC and packed depth-stencil are unsupported");
                return;
            }
            const auto &range = access->_access;
            if (is_volume && (desc._array_layers != 1u || selection._array_slice != 0u || selection._array_slice_count != 1u ||
                (!range._all_sub_resources && (range._array_slice != 0u || range._array_slice_count != 1u))))
            {
                reject(ECapturedTextureStatus::kUnsupported, "A 3D mip is one complete volume subresource; W slices are not array layers");
                return;
            }
            if (!WithinRange(selection._mip_level, selection._mip_count, 0u, desc._mip_levels) ||
                !WithinRange(selection._array_slice, selection._array_slice_count, 0u, desc._array_layers) ||
                (!range._all_sub_resources && (!WithinRange(selection._mip_level, selection._mip_count, range._mip_level, range._mip_count) ||
                !WithinRange(selection._array_slice, selection._array_slice_count, range._array_slice, range._array_slice_count))))
            {
                reject(ECapturedTextureStatus::kUnsupported, "Selected mip/slice range is outside the declared access");
                return;
            }
            const u64 subresource_count = static_cast<u64>(selection._mip_count) * selection._array_slice_count;
            if (subresource_count > image_limit - session._captured_images.size())
            {
                reject(ECapturedTextureStatus::kBudgetExceeded, "Capture exceeds the bounded subresource result count");
                return;
            }
            for (u32 slice = 0u; slice < selection._array_slice_count; ++slice)
                for (u32 mip = 0u; mip < selection._mip_count; ++mip)
                {
                    identity._mip_level = selection._mip_level + mip;
                    identity._array_slice = selection._array_slice + slice;
                    auto slot = add_slot(identity);
                    if (!slot)
                        break;
                    if (full_frame)
                    {
                        if (!identity._is_output)
                        {
                            const auto previous = std::find_if(read_only_images.begin(), read_only_images.end(), [&identity](const auto &entry)
                            {
                                return entry._handle_id == identity._resource_handle._id && entry._mip_level == identity._mip_level &&
                                    entry._array_slice == identity._array_slice;
                            });
                            if (previous != read_only_images.end() && slot->AliasFrom(previous->_source))
                                continue;
                        }
                        // Keep the original copy slot, never a read alias, so repeated reads do not form a recursive chain.
                        read_only_images.push_back({identity._resource_handle._id, identity._mip_level, identity._array_slice, slot});
                    }
                    CapturedTextureByteEstimate bytes;
                    String error;
                    const bool thumbnail = session._options._output_mode == EFrameCaptureOutputMode::kOutputThumbnails;
                    const u32 width = std::max(1u, desc._extent._width >> identity._mip_level);
                    const u32 height = std::max(1u, desc._extent._height >> identity._mip_level);
                    const u32 max_width = thumbnail ? session._options._thumbnail_width : 0u;
                    const u32 max_height = thumbnail ? session._options._thumbnail_height : 0u;
                    const bool estimated = (!thumbnail || (max_width != 0u && max_height != 0u)) && (is_volume
                        ? CapturedTextureImage::CalculateVolumeBytes(desc._format, width, height,
                            std::max(1u, desc._extent._depth >> identity._mip_level), max_width, max_height, bytes, error)
                        : CapturedTextureImage::CalculateBytes(desc._format, width, height, max_width, max_height, bytes, error));
                    if (!estimated)
                    {
                        slot->Fail(ECapturedTextureStatus::kUnsupported, error.empty() ? "Invalid thumbnail dimensions" : std::move(error));
                        session._image_statistics._is_partial = true;
                        continue;
                    }
                    auto gpu = session._image_statistics._gpu_preview_bytes;
                    auto readback = session._image_statistics._readback_bytes;
                    auto cpu = session._image_statistics._cpu_image_bytes;
                    // Full-frame history retains CPU pixels; Editor budgets its on-demand GPU preview cache independently.
                    if ((!full_frame && !Reserve(bytes._gpu_preview_bytes, session._options._gpu_preview_budget, gpu)) ||
                        !Reserve(bytes._readback_bytes, session._options._readback_budget, readback) ||
                        !Reserve(bytes._cpu_image_bytes, session._options._cpu_image_budget, cpu))
                    {
                        slot->Fail(ECapturedTextureStatus::kBudgetExceeded, full_frame
                            ? "Full-frame readback / retained CPU image budget exceeded before recording"
                            : (is_volume ? "GPU preview / readback / CPU volume + immutable plane + upload backing budget exceeded before recording"
                                : "GPU preview / readback / CPU image budget exceeded before recording"));
                        session._image_statistics._is_partial = true;
                        continue;
                    }
                    session._image_statistics._gpu_preview_bytes = gpu;
                    session._image_statistics._readback_bytes = readback;
                    session._image_statistics._cpu_image_bytes = cpu;
                }
        };
        if (full_frame)
        {
            Vector<const RenderGraphPassSnapshot *> ordered_passes;
            ordered_passes.reserve(snapshot._passes.size());
            for (const auto &pass : snapshot._passes) ordered_passes.push_back(&pass);
            std::stable_sort(ordered_passes.begin(), ordered_passes.end(), [](const auto *left, const auto *right)
            { return left->_sorted_index < right->_sorted_index; });
            for (const auto *pass : ordered_passes)
                for (bool is_output : {false, true})
                    for (const auto &access : pass->_accesses)
                    {
                        if (!access._is_texture || access._is_output != is_output)
                            continue;
                        if (is_output)
                        {
                            // Any declared write invalidates previous physical contents, including discarded or debugger-internal writes.
                            std::erase_if(read_only_images, [&access](const auto &entry)
                            {
                                const auto &range = access._access;
                                return entry._handle_id == access._handle._id && (range._all_sub_resources ||
                                    (WithinRange(entry._mip_level, 1u, range._mip_level, range._mip_count) &&
                                    WithinRange(entry._array_slice, 1u, range._array_slice, range._array_slice_count)));
                            });
                        }
                        if (pass->_is_debugger_internal)
                            continue;
                        CapturedTextureSelection selection;
                        selection._view_id = snapshot._view_id;
                        selection._pass_record_index = pass->_record_index;
                        selection._access_index = access._access_index;
                        selection._is_output = access._is_output;
                        const auto texture = std::find_if(snapshot._textures.begin(), snapshot._textures.end(), [&access](const auto &entry)
                        {
                            return entry._handle._id == access._handle._id;
                        });
                        if (access._access._all_sub_resources)
                        {
                            if (texture != snapshot._textures.end() && texture->_has_physical_desc)
                            {
                                selection._mip_count = texture->_physical_desc._mip_levels;
                                selection._array_slice_count = texture->_physical_desc._array_layers;
                            }
                        }
                        else
                        {
                            selection._mip_level = access._access._mip_level;
                            selection._mip_count = access._access._mip_count;
                            selection._array_slice = access._access._array_slice;
                            selection._array_slice_count = access._access._array_slice_count;
                        }
                        prepare_selection(selection);
                    }
        }
        else
        {
            for (u32 index = 0u; index < session._texture_selection_matched.size(); ++index)
            {
                const auto &selection = session._options._texture_selections[index];
                if (selection._view_id != snapshot._view_id || selection._execution_ordinal != ordinal)
                    continue;
                session._texture_selection_matched[index] = true;
                prepare_selection(selection);
            }
        }
    }

    void CapturedTextureCapture::RecordPass(FrameCaptureSession &session, RenderGraph &graph, const CompiledRenderPass &pass,
        CommandBuffer &cmd, const RenderGraphDebugSnapshot &snapshot, bool is_output)
    {
        const u32 record = graph.GetPassRecordIndex(pass);
        for (const auto &slot : session._captured_images)
        {
            if (slot->IsAlias()) continue;
            const auto result = slot->Snapshot();
            const auto &identity = result._identity;
            if (result._status != ECapturedTextureStatus::kPending || identity._graph_execution_id != snapshot._execution_id ||
                identity._pass_record_index != record || identity._is_output != is_output)
                continue;
            const auto &accesses = is_output ? pass._pass->_output_access_records : pass._pass->_input_access_records;
            if (identity._access_index >= accesses.size() || accesses[identity._access_index]._handle != identity._resource_handle)
            {
                slot->Fail(ECapturedTextureStatus::kFailed, "Compiled access identity mismatch");
                continue;
            }
            auto *texture = graph.Resolve<Texture>(identity._resource_handle);
            const u32 subresource = texture ? texture->CalculateSubResIndex(static_cast<u16>(identity._mip_level),
                static_cast<u16>(identity._array_slice)) : ~0u;
            const auto usage = std::find_if(pass._resource_usages.begin(), pass._resource_usages.end(), [&identity, subresource](const auto &entry)
            {
                return entry._handle == identity._resource_handle && (entry._sub_resource == kTotalSubRes || entry._sub_resource == subresource);
            });
            if (!texture || usage == pass._resource_usages.end())
            {
                slot->Fail(ECapturedTextureStatus::kFailed, "Capture texture or compiled subresource state unavailable");
                continue;
            }
            ImageCaptureTextureDesc desc;
            desc._all_sub_resources = false;
            desc._mip_level = identity._mip_level;
            desc._array_slice = identity._array_slice;
            desc._has_explicit_restore_state = true;
            desc._restore_state = usage->_required_state;
            Vector<RenderTexture *> no_targets;
            cmd.SetRenderTargets(no_targets, nullptr);
            StartReadback(slot, cmd, texture, desc, session._options, session._options._readback_budget);
        }
    }

    void CapturedTextureCapture::Seal(FrameCaptureSession &session)
    {
        for (u32 index = 0u; index < session._texture_selection_matched.size(); ++index)
        {
            if (session._texture_selection_matched[index])
                continue;
            session._image_statistics._is_partial = true;
            if (session._captured_images.size() >= kMaxCapturedTextureImages ||
                !session.TryReserveCaptureMemory(sizeof(CapturedTextureImageSlot) + sizeof(Ref<CapturedTextureImageSlot>) + 512u))
            {
                ++session._image_statistics._rejected_selection_count;
                continue;
            }
            const auto &selection = session._options._texture_selections[index];
            CapturedTextureIdentity identity;
            identity._capture_revision = session._capture_revision;
            identity._frame_index = session._frame_index;
            identity._view_id = selection._view_id;
            identity._pass_record_index = selection._pass_record_index;
            identity._access_index = selection._access_index;
            identity._is_output = selection._is_output;
            identity._mip_level = selection._mip_level;
            identity._array_slice = selection._array_slice;
            auto slot = MakeRef<CapturedTextureImageSlot>(identity);
            slot->Fail(ECapturedTextureStatus::kNotFound, "Selected View/execution was not present in the captured frame");
            session._captured_images.push_back(std::move(slot));
        }
    }
}
