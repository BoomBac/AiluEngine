#include "pch.h"
#include "RenderGraphTextureDebugger.h"

#include "Framework/Common/ResourceMgr.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Texture.h"
#include "RHI/Device.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace Ailu::Render
{
    void RenderGraphTextureDebugger::Record(const Camera &cam, RDG::RenderGraph &graph, GraphicsContext &context)
    {
        AppendDebugTexturePreviewPass(cam, graph, context);
        AppendDebugTextureThumbnailPasses(cam, graph, context);
    }

    void RenderGraphTextureDebugger::SetDebugTexturePreviewRequest(u64 camera_runtime_id, String resource_name,
                                                 u32 pass_record_index, String pass_name, u32 pass_ordinal,
                                                 u32 access_index, bool is_output, u32 mip_level, u32 array_slice,
                                                 u32 display_mode, u32 exposure_index, u32 color_space_mode)
    {
        std::lock_guard lock(_debug_texture_preview_mutex);
        if (_debug_texture_preview_camera_id != camera_runtime_id || _debug_texture_preview_resource_name != resource_name)
        {
            ++_debug_texture_preview_request_generation;
            _debug_texture_preview_texture = nullptr;
            _debug_texture_preview_valid = false;
        }
        if (_debug_texture_preview_pass_record_index != pass_record_index ||
            _debug_texture_preview_pass_name != pass_name || _debug_texture_preview_pass_ordinal != pass_ordinal ||
            _debug_texture_preview_access_index != access_index || _debug_texture_preview_is_output != is_output)
        {
            ++_debug_texture_preview_request_generation;
            _debug_texture_preview_texture = nullptr;
            _debug_texture_preview_valid = false;
        }
        _debug_texture_preview_camera_id = camera_runtime_id;
        _debug_texture_preview_resource_name = std::move(resource_name);
        _debug_texture_preview_pass_record_index = pass_record_index;
        _debug_texture_preview_pass_name = std::move(pass_name);
        _debug_texture_preview_pass_ordinal = pass_ordinal;
        _debug_texture_preview_access_index = access_index;
        _debug_texture_preview_is_output = is_output;
        if (_debug_texture_preview_mip_level != mip_level || _debug_texture_preview_array_slice != array_slice)
        {
            ++_debug_texture_preview_request_generation;
            _debug_texture_preview_texture = nullptr;
            _debug_texture_preview_valid = false;
        }
        _debug_texture_preview_mip_level = mip_level;
        _debug_texture_preview_array_slice = array_slice;
        if (_debug_texture_preview_display_mode != display_mode)
        {
            ++_debug_texture_preview_request_generation;
            _debug_texture_preview_texture = nullptr;
            _debug_texture_preview_valid = false;
        }
        _debug_texture_preview_display_mode = display_mode;
        if (_debug_texture_preview_exposure_index != exposure_index ||
            _debug_texture_preview_color_space_mode != color_space_mode)
        {
            ++_debug_texture_preview_request_generation;
            _debug_texture_preview_texture = nullptr;
            _debug_texture_preview_valid = false;
        }
        _debug_texture_preview_exposure_index = exposure_index;
        _debug_texture_preview_color_space_mode = color_space_mode;
        if (_debug_texture_preview_resource_name.empty())
        {
            _debug_texture_preview_texture = nullptr;
            _debug_texture_preview_valid = false;
        }
    }

    Ref<RenderTexture> RenderGraphTextureDebugger::GetDebugTexturePreview() const
    {
        std::lock_guard lock(_debug_texture_preview_mutex);
        return _debug_texture_preview_valid ? _debug_texture_preview_texture : Ref<RenderTexture>{};
    }

    void RenderGraphTextureDebugger::SetDebugTexturePreviewFrozen(bool frozen)
    {
        std::lock_guard lock(_debug_texture_preview_mutex);
        _debug_texture_preview_frozen = frozen;
    }

    bool RenderGraphTextureDebugger::IsDebugTexturePreviewFrozen() const
    {
        std::lock_guard lock(_debug_texture_preview_mutex);
        return _debug_texture_preview_frozen;
    }

    void RenderGraphTextureDebugger::SetDebugTextureThumbnailRequests(u64 camera_runtime_id,
                                                     Vector<DebugTexturePreviewSelection> selections,
                                                     bool capture_all, bool realtime)
    {
        std::lock_guard lock(_debug_texture_preview_mutex);
        bool changed = _debug_texture_thumbnail_camera_id != camera_runtime_id ||
            _debug_texture_thumbnail_selections.size() != selections.size();
        if (!changed)
        {
            for (u32 index = 0u; index < selections.size(); ++index)
            {
                const auto &lhs = _debug_texture_thumbnail_selections[index];
                const auto &rhs = selections[index];
                if (lhs._resource_name != rhs._resource_name || lhs._pass_record_index != rhs._pass_record_index ||
                    lhs._pass_name != rhs._pass_name || lhs._access_index != rhs._access_index ||
                    lhs._is_output != rhs._is_output)
                {
                    changed = true;
                    break;
                }
            }
        }
        if (changed)
        {
            ++_debug_texture_thumbnail_generation;
            _debug_texture_thumbnail_camera_id = camera_runtime_id;
            _debug_texture_thumbnail_selections = std::move(selections);
            _debug_texture_thumbnail_results.clear();
            _debug_texture_thumbnail_status.clear();
        }
        _debug_texture_thumbnail_realtime = realtime;
        if (capture_all && !_debug_texture_thumbnail_selections.empty())
        {
            ++_debug_texture_thumbnail_generation;
            _debug_texture_thumbnail_results.clear();
            _debug_texture_thumbnail_status = "Capture All pending one graph execution";
            _debug_texture_thumbnail_capture_pending = true;
            _debug_texture_preview_frozen = false;
        }
        else if (capture_all)
        {
            _debug_texture_thumbnail_status = "Capture All rejected: no previewable textures in the selected graph";
            _debug_texture_thumbnail_capture_pending = false;
        }
        if (_debug_texture_thumbnail_camera_id == 0u || _debug_texture_thumbnail_selections.empty())
        {
            _debug_texture_thumbnail_results.clear();
            _debug_texture_thumbnail_capture_pending = false;
        }
    }

    Vector<DebugTexturePreviewResult> RenderGraphTextureDebugger::GetDebugTextureThumbnailResults() const
    {
        std::lock_guard lock(_debug_texture_preview_mutex);
        return _debug_texture_thumbnail_results;
    }

    String RenderGraphTextureDebugger::GetDebugTextureThumbnailStatus() const
    {
        std::lock_guard lock(_debug_texture_preview_mutex);
        return _debug_texture_thumbnail_status;
    }

    void RenderGraphTextureDebugger::AppendDebugTextureThumbnailPasses(const Camera &cam, RDG::RenderGraph &graph, GraphicsContext &context)
    {
        Vector<DebugTexturePreviewSelection> selections;
        u64 request_generation = 0u;
        bool capture_all = false;
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_preview_frozen)
                return;
            if (_debug_texture_thumbnail_camera_id == 0u || _debug_texture_thumbnail_selections.empty())
            {
                _debug_texture_thumbnail_targets.clear();
                return;
            }
            if (_debug_texture_thumbnail_camera_id != cam.RuntimeId())
                return;
            selections = _debug_texture_thumbnail_selections;
            request_generation = _debug_texture_thumbnail_generation;
            capture_all = _debug_texture_thumbnail_capture_pending;
            if (!capture_all && !_debug_texture_thumbnail_realtime && (context.GetFrameCount() % 4u) != 0u)
                return;
        }

        constexpr u64 kCaptureBudgetBytes = 64ull * 1024ull * 1024ull;
        constexpr u32 kMaximumThumbnailCount = 128u;
        if (selections.size() > kMaximumThumbnailCount)
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_thumbnail_generation == request_generation)
            {
                _debug_texture_thumbnail_status = std::format("Request rejected: {} textures exceed the {} thumbnail limit",
                    selections.size(), kMaximumThumbnailCount);
                _debug_texture_thumbnail_capture_pending = false;
            }
            return;
        }

        for (auto target_iter = _debug_texture_thumbnail_targets.begin();
             target_iter != _debug_texture_thumbnail_targets.end();)
        {
            const bool is_requested = std::any_of(selections.begin(), selections.end(), [&target_iter](const auto &selection)
            {
                return selection._resource_name == target_iter->first;
            });
            if (is_requested)
                ++target_iter;
            else
                target_iter = _debug_texture_thumbnail_targets.erase(target_iter);
        }

        struct PendingThumbnail
        {
            DebugTexturePreviewSelection _selection;
            RDG::RGHandle _source_handle{};
            RHI::TextureDesc _source_desc{};
            Ref<RenderTexture> _target;
            u64 _source_bytes = 0u;
        };
        Vector<PendingThumbnail> pending;
        pending.reserve(selections.size());
        u64 estimated_source_bytes = 0u;
        bool source_budget_limited = false;
        for (const auto &selection: selections)
        {
            RDG::RGHandle source_handle{};
            if (!graph.GetPassAccessTextureHandle(selection._pass_record_index, selection._pass_name,
                    selection._access_index, selection._is_output, selection._resource_name, source_handle))
                continue;
            RHI::TextureDesc source_desc{};
            if (!graph.GetPhysicalTextureDesc(source_handle, source_desc) ||
                source_desc._dimension != RHI::ETextureDimension::k2D || source_desc._sample_count != 1u ||
                source_desc._extent._width == 0u || source_desc._extent._height == 0u)
                continue;
            const auto &format = RHI::GetFormatInfo(source_desc._format);
            const bool is_depth = RHI::HasAnyFlags(format._aspects, RHI::EFormatAspect::kDepth);
            const bool supported_color = source_desc._format == RHI::EPixelFormat::kRGBA8Unorm ||
                source_desc._format == RHI::EPixelFormat::kRGBA8UnormSrgb ||
                source_desc._format == RHI::EPixelFormat::kRGBA16Float;
            const bool supported_depth = source_desc._format == RHI::EPixelFormat::kD16Unorm ||
                source_desc._format == RHI::EPixelFormat::kD24UnormS8Uint ||
                source_desc._format == RHI::EPixelFormat::kD32Float ||
                source_desc._format == RHI::EPixelFormat::kD32FloatS8Uint;
            RHI::FormatCapabilities source_capabilities;
            RHI::FormatCapabilities target_capabilities;
            const RHI::EFormatAspect source_aspect = is_depth ? RHI::EFormatAspect::kDepth : RHI::EFormatAspect::kColor;
            const RHI::EPixelFormat target_format = source_desc._format == RHI::EPixelFormat::kRGBA16Float
                ? RHI::EPixelFormat::kRGBA16Float : RHI::EPixelFormat::kRGBA8Unorm;
            if ((!supported_color && !(is_depth && supported_depth)) || format._bytes_per_block == 0u ||
                !RHI::HasAnyFlags(source_desc._usage, RHI::ETextureUsage::kSampled) ||
                (selection._is_output && source_desc._sample_count != 1u) ||
                context.Device().QueryFormat(source_desc._format, RHI::ETextureDimension::k2D, source_aspect,
                                                  source_capabilities) != RHI::EFormatStatus::kSuccess ||
                !source_capabilities._sampled ||
                context.Device().QueryFormat(target_format, RHI::ETextureDimension::k2D, RHI::EFormatAspect::kColor,
                                                  target_capabilities) != RHI::EFormatStatus::kSuccess ||
                !target_capabilities._color_attachment)
                continue;

            u64 source_bytes = 0u;
            u32 mip_width = source_desc._extent._width;
            u32 mip_height = source_desc._extent._height;
            for (u32 mip = 0u; mip < source_desc._mip_levels; ++mip)
            {
                const u64 blocks_x = (mip_width + format._block_width - 1u) / format._block_width;
                const u64 blocks_y = (mip_height + format._block_height - 1u) / format._block_height;
                source_bytes += blocks_x * blocks_y * format._bytes_per_block * source_desc._array_layers;
                mip_width = std::max(1u, mip_width >> 1u);
                mip_height = std::max(1u, mip_height >> 1u);
            }
            if (source_desc._extent._depth > 1u)
                source_bytes *= source_desc._extent._depth;
            estimated_source_bytes += source_bytes;
            if (estimated_source_bytes > kCaptureBudgetBytes)
            {
                source_budget_limited = true;
                break;
            }

            const auto target_found = _debug_texture_thumbnail_targets.find(selection._resource_name);
            Ref<RenderTexture> target = target_found != _debug_texture_thumbnail_targets.end() ? target_found->second : nullptr;
            if (target == nullptr)
            {
                TextureDesc target_desc(96u, 64u, target_format == RHI::EPixelFormat::kRGBA16Float
                    ? ERenderTargetFormat::kRGBAHalf : ERenderTargetFormat::kDefault);
                target_desc._is_linear = true;
                target_desc._is_readable = true;
                target = RenderTexture::Create(target_desc, "RenderGraphTextureThumbnail");
                if (target != nullptr)
                    _debug_texture_thumbnail_targets.emplace(selection._resource_name, target);
            }
            if (target == nullptr)
                continue;
            pending.push_back({selection, source_handle, source_desc, std::move(target), source_bytes});
        }

        if (capture_all && (estimated_source_bytes > kCaptureBudgetBytes || pending.size() != selections.size()))
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_thumbnail_generation == request_generation)
            {
                _debug_texture_thumbnail_status = estimated_source_bytes > kCaptureBudgetBytes
                    ? "Capture All rejected: source set exceeds the 64 MiB budget"
                    : std::format("Capture All incomplete: {} of {} resources are previewable",
                                  pending.size(), selections.size());
                _debug_texture_thumbnail_capture_pending = false;
            }
            return;
        }

        auto *base_blit_material = ResourceMgr::Get().Get<Material>("Runtime/Material/Blit");
        if (base_blit_material == nullptr)
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_thumbnail_generation == request_generation)
            {
                _debug_texture_thumbnail_status = "Preview material is unavailable";
                _debug_texture_thumbnail_capture_pending = false;
            }
            return;
        }
        Vector<DebugTexturePreviewResult> published;
        published.reserve(pending.size());
        for (auto &thumbnail: pending)
        {
            const bool is_depth = RHI::HasAnyFlags(RHI::GetFormatInfo(thumbnail._source_desc._format)._aspects,
                                                    RHI::EFormatAspect::kDepth);
            Ref<Material> material = base_blit_material->CreateInstance();
            if (material == nullptr)
                continue;
            material->SetVector("_DebugViewParams", Vector4f(is_depth ? 5.0f : 0.0f, 0.0f, 0.0f,
                thumbnail._source_desc._format == RHI::EPixelFormat::kRGBA8UnormSrgb ? 1.0f : 0.0f));
            const f32 near_plane = cam.Near();
            const f32 far_plane = cam.Far();
            const bool depth_params_valid = std::isfinite(near_plane) && std::isfinite(far_plane) &&
                near_plane > 0.0f && far_plane > near_plane;
            material->SetVector("_DebugDepthParams", Vector4f(near_plane, far_plane,
                cam.Type() == ECameraType::kPerspective ? 1.0f : 0.0f, depth_params_valid ? 1.0f : 0.0f));
            const u16 source_view_index = 0u;
            const bool added = graph.AddBoundaryPreviewPass(thumbnail._selection._pass_record_index,
                thumbnail._selection._pass_name, thumbnail._selection._access_index, thumbnail._selection._is_output,
                thumbnail._selection._resource_name, thumbnail._target.get(), material, source_view_index, 2u, 0u, 0u,
                [this, request_generation]
                {
                    std::lock_guard lock(_debug_texture_preview_mutex);
                    return _debug_texture_thumbnail_generation == request_generation;
                });
            if (added)
                published.push_back({thumbnail._selection._resource_name, thumbnail._target,
                    context.GetFrameCount(), request_generation});
        }

        std::lock_guard lock(_debug_texture_preview_mutex);
        if (_debug_texture_thumbnail_generation == request_generation)
        {
            if (capture_all && published.size() != selections.size())
            {
                _debug_texture_thumbnail_results.clear();
                _debug_texture_thumbnail_capture_pending = false;
                _debug_texture_thumbnail_status = std::format("Capture All failed: only {} of {} boundary passes were added",
                    published.size(), selections.size());
            }
            else
            {
                _debug_texture_thumbnail_results = std::move(published);
                _debug_texture_thumbnail_status = capture_all
                    ? std::format("Captured {} textures from frame {}", _debug_texture_thumbnail_results.size(),
                                  context.GetFrameCount())
                    : std::format("{} of {} thumbnail passes recorded{}", _debug_texture_thumbnail_results.size(), selections.size(),
                                  source_budget_limited ? " (64 MiB budget limited)" : "");
                if (capture_all)
                {
                    _debug_texture_thumbnail_capture_pending = false;
                    _debug_texture_preview_frozen = true;
                }
            }
        }
    }

    void RenderGraphTextureDebugger::AppendDebugTexturePreviewPass(const Camera &cam, RDG::RenderGraph &graph, GraphicsContext &context)
    {
        u64 camera_runtime_id = 0u;
        u64 request_generation = 0u;
        String resource_name;
        u32 pass_record_index = ~0u;
        String pass_name;
        u32 pass_ordinal = 0u;
        u32 access_index = 0u;
        u32 mip_level = 0u;
        u32 array_slice = 0u;
        u32 display_mode = 0u;
        u32 exposure_index = 2u;
        u32 color_space_mode = 0u;
        bool is_output = false;
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_preview_frozen)
                return;
            request_generation = _debug_texture_preview_request_generation;
            camera_runtime_id = _debug_texture_preview_camera_id;
            resource_name = _debug_texture_preview_resource_name;
            pass_record_index = _debug_texture_preview_pass_record_index;
            pass_name = _debug_texture_preview_pass_name;
            pass_ordinal = _debug_texture_preview_pass_ordinal;
            access_index = _debug_texture_preview_access_index;
            mip_level = _debug_texture_preview_mip_level;
            array_slice = _debug_texture_preview_array_slice;
            display_mode = _debug_texture_preview_display_mode;
            exposure_index = _debug_texture_preview_exposure_index;
            color_space_mode = _debug_texture_preview_color_space_mode;
            is_output = _debug_texture_preview_is_output;
        }
        if (resource_name.empty() || camera_runtime_id != cam.RuntimeId())
            return;

        RDG::RGHandle source_handle{};
        const bool source_found = pass_record_index == ~0u
            ? graph.GetUniqueTextureHandle(resource_name, source_handle)
            : graph.GetPassAccessTextureHandle(pass_record_index, pass_name, access_index, is_output,
                                                     resource_name, source_handle);
        if (!source_found)
            return;
        RHI::TextureDesc source_desc{};
        if (!graph.GetPhysicalTextureDesc(source_handle, source_desc))
            return;
        Material *base_blit_material = ResourceMgr::Get().Get<Material>("Runtime/Material/Blit");
        if (base_blit_material == nullptr)
            return;

        const bool source_is_depth = RHI::HasAnyFlags(RHI::GetFormatInfo(source_desc._format)._aspects,
                                                       RHI::EFormatAspect::kDepth);
        const bool depth_format_supported = source_desc._format == RHI::EPixelFormat::kD16Unorm ||
            source_desc._format == RHI::EPixelFormat::kD24UnormS8Uint ||
            source_desc._format == RHI::EPixelFormat::kD32Float ||
            source_desc._format == RHI::EPixelFormat::kD32FloatS8Uint;
        const bool color_format_supported = source_desc._format == RHI::EPixelFormat::kRGBA8Unorm ||
            source_desc._format == RHI::EPixelFormat::kRGBA8UnormSrgb ||
            source_desc._format == RHI::EPixelFormat::kRGBA16Float;
        if (source_desc._dimension != RHI::ETextureDimension::k2D || source_desc._sample_count != 1u ||
            source_desc._mip_levels == 0u || mip_level >= source_desc._mip_levels || array_slice >= source_desc._array_layers ||
            (!color_format_supported && !(source_is_depth && depth_format_supported)) ||
            !RHI::HasAnyFlags(source_desc._usage, RHI::ETextureUsage::kSampled) ||
            source_desc._extent._width > 0xFFFFu || source_desc._extent._height > 0xFFFFu)
            return;
        if ((!source_is_depth && display_mode > 4u) || (source_is_depth && (display_mode < 5u || display_mode > 6u)) ||
            exposure_index > 4u || color_space_mode > 1u)
            return;
        const u16 blit_pass_index = 2u;

        const u64 source_view_index_value = static_cast<u64>(source_desc._mip_levels) * array_slice + mip_level;
        if (source_view_index_value >= 9999u)
            return;
        const u16 source_view_index = static_cast<u16>(source_view_index_value);

        RHI::FormatCapabilities source_caps;
        RHI::FormatCapabilities preview_caps;
        const RHI::EFormatAspect source_aspect = source_is_depth ? RHI::EFormatAspect::kDepth : RHI::EFormatAspect::kColor;
        if (context.Device().QueryFormat(source_desc._format, RHI::ETextureDimension::k2D,
                                             source_aspect, source_caps) != RHI::EFormatStatus::kSuccess ||
            !source_caps._sampled ||
            context.Device().QueryFormat(source_desc._format == RHI::EPixelFormat::kRGBA16Float
                                                 ? RHI::EPixelFormat::kRGBA16Float : RHI::EPixelFormat::kRGBA8Unorm,
                                             RHI::ETextureDimension::k2D,
                                             RHI::EFormatAspect::kColor, preview_caps) != RHI::EFormatStatus::kSuccess ||
            !preview_caps._color_attachment)
            return;

        const ERenderTargetFormat preview_format = source_desc._format == RHI::EPixelFormat::kRGBA16Float
            ? ERenderTargetFormat::kRGBAHalf : ERenderTargetFormat::kDefault;
        const RHI::EPixelFormat preview_rhi_format = source_desc._format == RHI::EPixelFormat::kRGBA16Float
            ? RHI::EPixelFormat::kRGBA16Float : RHI::EPixelFormat::kRGBA8Unorm;
        const u32 preview_width = std::max(1u, source_desc._extent._width >> mip_level);
        const u32 preview_height = std::max(1u, source_desc._extent._height >> mip_level);
        TextureDesc preview_desc(static_cast<u16>(preview_width), static_cast<u16>(preview_height), preview_format);
        preview_desc._is_linear = true;
        preview_desc._is_readable = true;
        Ref<RenderTexture> preview;
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            preview = _debug_texture_preview_texture;
        }
        const auto current_desc = preview != nullptr ? preview->GetPhysicalTextureDesc() : RHI::TextureDesc{};
        if (preview == nullptr || current_desc._extent._width != preview_width ||
            current_desc._extent._height != preview_height || current_desc._format != preview_rhi_format)
        {
            auto resized_preview = RenderTexture::Create(preview_desc, "RenderGraphTextureDebuggerPreview");
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_preview_request_generation != request_generation)
                return;
            _debug_texture_preview_texture = std::move(resized_preview);
            preview = _debug_texture_preview_texture;
        }
        if (preview == nullptr)
            return;

        Ref<Material> blit_material = base_blit_material->CreateInstance();
        if (blit_material == nullptr)
            return;
        static constexpr f32 kExposureStops[] = {-4.0f, -2.0f, 0.0f, 2.0f, 4.0f};
        const f32 camera_near = cam.Near();
        const f32 camera_far = cam.Far();
        const bool has_depth_linearization = std::isfinite(camera_near) && std::isfinite(camera_far) &&
            camera_near > 0.0f && camera_far > camera_near;
        if (display_mode == 6u && !has_depth_linearization)
            return;
        const bool source_is_srgb = source_desc._format == RHI::EPixelFormat::kRGBA8UnormSrgb;
        blit_material->SetVector("_DebugViewParams", Vector4f(static_cast<f32>(display_mode),
            kExposureStops[exposure_index], static_cast<f32>(color_space_mode), source_is_srgb ? 1.0f : 0.0f));
        blit_material->SetVector("_DebugDepthParams", Vector4f(camera_near, camera_far,
            cam.Type() == ECameraType::kPerspective ? 1.0f : 0.0f, has_depth_linearization ? 1.0f : 0.0f));

        if (pass_record_index != ~0u)
        {
            const auto request_is_current = [this, request_generation]
            {
                std::lock_guard lock(_debug_texture_preview_mutex);
                return _debug_texture_preview_request_generation == request_generation;
            };
            const bool added = graph.AddBoundaryPreviewPass(pass_record_index, pass_name, access_index,
                is_output, resource_name, preview.get(), blit_material, source_view_index,
                blit_pass_index, mip_level, array_slice, request_is_current);
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_preview_request_generation == request_generation)
                _debug_texture_preview_valid = added;
            return;
        }

        const RDG::RGHandle preview_target_handle = graph.Import(preview.get());
        graph.AddPass("RenderGraphTextureDebuggerPreview", RDG::PassDesc(),
            [source_handle, preview_target_handle, mip_level, array_slice](RDG::RenderGraphBuilder &builder)
            {
                builder.ReadRange(source_handle, EResourceUsage::kReadSRV, mip_level, 1u, array_slice, 1u);
                (void)builder.Write(preview_target_handle, EResourceUsage::kWriteRTV);
            },
            [this, source_handle, preview_target_handle, blit_material, preview, request_generation,
             source_view_index, blit_pass_index]
            (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &)
            {
                if (preview == nullptr)
                    return;
                {
                    std::lock_guard lock(_debug_texture_preview_mutex);
                    if (_debug_texture_preview_request_generation != request_generation)
                        return;
                }
                auto *source_texture = graph.Resolve<Texture>(source_handle);
                auto *target_texture = graph.Resolve<RenderTexture>(preview_target_handle);
                if (source_texture == nullptr || target_texture == nullptr)
                    return;
                cmd->Blit(source_texture, target_texture, source_view_index, RenderTexture::kMainRTVIndex,
                          blit_material.get(), blit_pass_index);
            });
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_preview_request_generation == request_generation)
                _debug_texture_preview_valid = true;
        }
    }
}
