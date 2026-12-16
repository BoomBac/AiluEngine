#include "Render/RenderingData.h"
#include "pch.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineRuntime.h"
#include "Render/RenderDefaults.h"
#include "RenderGraphTextureDebugger.h"

#include "Framework/Common/AssetSystem.h"
#include "Assets/AssetDatabase.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Texture.h"
#include "RHI/Device.h"
#include "Render/Features/MiscPasses.h"

#include <algorithm>
#include <mutex>
#include <cmath>
#include <format>

namespace Ailu::Render
{
    RenderGraphTextureDebugger::RenderGraphTextureDebugger()
    {
        auto *resources = AssetSystem::TryGet();
        if (resources != nullptr)
        {
            const auto record = resources->Database().Find(StringView("engine://Shaders/hlsl/blit_volume.alasset"));
            if (record)
            {
                resources->LoadSnapshot<Shader>(record->_guid);
                _debug_texture_volume_plane_shader_handle = resources->GetHandle<Shader>(record->_guid);
            }
        }
    }

    namespace
    {
        void ConfigurePreviewSource(Material &material, RHI::EPixelFormat format)
        {
            const auto &info = RHI::GetFormatInfo(format);
            DebugTextureIntegerMapping mapping;
            GetDebugTextureIntegerMapping(format, mapping);
            material.SetVector("_DebugSourceParams", Vector4f(static_cast<f32>(info._channel_count),
                static_cast<f32>(GetDebugTextureSampleKind(format)), 0.0f, 0.0f));
            material.SetVector("_DebugIntegerScale", Vector4f(mapping._scale[0], mapping._scale[1], mapping._scale[2], mapping._scale[3]));
            material.SetVector("_DebugIntegerBias", Vector4f(mapping._bias[0], mapping._bias[1], mapping._bias[2], mapping._bias[3]));
        }
    }

    void RenderGraphTextureDebugger::Record(const Camera &cam, u64 current_view_id, RDG::RenderGraph &graph, GraphicsContext &context, u64 frame_id)
    {
        AppendDebugTexturePreviewPass(cam, current_view_id, graph, context, frame_id);
        AppendDebugTextureThumbnailPasses(cam, current_view_id, graph, context, frame_id);
    }

    void RenderGraphTextureDebugger::SetDebugTextureVolumeView(const DebugTextureVolumeView &view)
    {
        std::lock_guard lock(_debug_texture_preview_mutex);
        if (_debug_texture_preview_frozen) return;
        const auto &old = _debug_texture_volume_view;
        if (old._mode == view._mode && old._slice_x == view._slice_x && old._slice_y == view._slice_y && old._slice_z == view._slice_z &&
            old._camera_position == view._camera_position && old._view_width == view._view_width && old._view_height == view._view_height &&
            old._density_scale == view._density_scale) return;
        const bool layout_changed = old._mode != view._mode || old._view_width != view._view_width || old._view_height != view._view_height;
        _debug_texture_volume_view = view;
        // Camera/voxel/gain edits do not change the source identity or target layout. Keep the last actual image and let in-flight poses finish;
        // cancelling every older pose can starve publication during a continuous native drag. Draw callbacks snapshot all view constants by value.
        if (layout_changed)
        {
            ++_debug_texture_preview_request_generation;
            _debug_texture_preview_texture = nullptr;
            _debug_texture_volume_drawer = nullptr;
            _debug_texture_preview_valid = false;
            _debug_texture_preview_source_frame = 0u;
        }
        _debug_texture_preview_status = _debug_texture_preview_valid ? "Updating 3D view; displaying the last recorded source frame" :
            "Waiting for the selected 3D access boundary";
    }

    String RenderGraphTextureDebugger::GetDebugTexturePreviewStatus() const
    { std::lock_guard lock(_debug_texture_preview_mutex); return _debug_texture_preview_status; }
    u64 RenderGraphTextureDebugger::GetDebugTexturePreviewSourceFrame() const
    { std::lock_guard lock(_debug_texture_preview_mutex); return _debug_texture_preview_source_frame; }

    void RenderGraphTextureDebugger::SetDebugTexturePreviewRequest(u64 view_id, String resource_name,
                                                 u32 pass_record_index, String pass_name, u32 pass_ordinal,
                                                 u32 access_index, bool is_output, u32 mip_level, u32 array_slice,
                                                 u32 display_mode, u32 exposure_index, u32 color_space_mode)
    {
        std::lock_guard lock(_debug_texture_preview_mutex);
        if (_debug_texture_preview_frozen && !resource_name.empty()) return;
        if (_debug_texture_preview_view_id != view_id || _debug_texture_preview_resource_name != resource_name)
        {
            ++_debug_texture_preview_request_generation;
            _debug_texture_preview_texture = nullptr;
            _debug_texture_volume_drawer = nullptr;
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
        _debug_texture_preview_view_id = view_id;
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

    void RenderGraphTextureDebugger::SetDebugTextureThumbnailRequests(u64 view_id,
                                                     Vector<DebugTexturePreviewSelection> selections,
                                                     bool capture_all, bool realtime)
    {
        std::lock_guard lock(_debug_texture_preview_mutex);
        bool changed = _debug_texture_thumbnail_view_id != view_id ||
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
            _debug_texture_thumbnail_view_id = view_id;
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
        if (_debug_texture_thumbnail_view_id == 0u || _debug_texture_thumbnail_selections.empty())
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

    void RenderGraphTextureDebugger::AppendDebugTextureThumbnailPasses(const Camera &cam, u64 current_view_id, RDG::RenderGraph &graph,
        GraphicsContext &context, u64 frame_id)
    {
        Vector<DebugTexturePreviewSelection> selections;
        u64 request_generation = 0u;
        bool capture_all = false;
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_preview_frozen)
                return;
            if (_debug_texture_thumbnail_view_id == 0u || _debug_texture_thumbnail_selections.empty())
            {
                _debug_texture_thumbnail_targets.clear();
                return;
            }
            if (_debug_texture_thumbnail_view_id != current_view_id)
                return;
            selections = _debug_texture_thumbnail_selections;
            request_generation = _debug_texture_thumbnail_generation;
            capture_all = _debug_texture_thumbnail_capture_pending;
            if (!capture_all && !_debug_texture_thumbnail_realtime && (frame_id % 4u) != 0u)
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
        u64 estimated_target_bytes = 0u;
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
            const bool supported_color = IsDebugTextureColorFormatSupported(source_desc._format);
            const bool supported_depth = source_desc._format == RHI::EPixelFormat::kD16Unorm ||
                source_desc._format == RHI::EPixelFormat::kD24UnormS8Uint ||
                source_desc._format == RHI::EPixelFormat::kD32Float ||
                source_desc._format == RHI::EPixelFormat::kD32FloatS8Uint;
            RHI::FormatCapabilities source_capabilities;
            RHI::FormatCapabilities target_capabilities;
            const RHI::EFormatAspect source_aspect = is_depth ? RHI::EFormatAspect::kDepth : RHI::EFormatAspect::kColor;
            constexpr auto kTargetFormat = RHI::EPixelFormat::kRGBA32Float;
            if ((!supported_color && !(is_depth && supported_depth)) || format._bytes_per_block == 0u ||
                !RHI::HasAnyFlags(source_desc._usage, RHI::ETextureUsage::kSampled) ||
                (selection._is_output && source_desc._sample_count != 1u) ||
                context.Device().QueryFormat(source_desc._format, RHI::ETextureDimension::k2D, source_aspect,
                                                  source_capabilities) != RHI::EFormatStatus::kSuccess ||
                !source_capabilities._shader_load ||
                context.Device().QueryFormat(kTargetFormat, RHI::ETextureDimension::k2D, RHI::EFormatAspect::kColor,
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
            constexpr u64 kThumbnailTargetBytes = 96ull * 64ull * 4ull * sizeof(f32);
            estimated_target_bytes += kThumbnailTargetBytes;
            if (estimated_source_bytes > kCaptureBudgetBytes || estimated_target_bytes > kDebugTexturePreviewBudgetBytes)
            {
                source_budget_limited = true;
                break;
            }

            const auto target_found = _debug_texture_thumbnail_targets.find(selection._resource_name);
            Ref<RenderTexture> target = target_found != _debug_texture_thumbnail_targets.end() ? target_found->second : nullptr;
            const auto target_desc = target != nullptr ? target->GetPhysicalTextureDesc() : RHI::TextureDesc{};
            if (target == nullptr || target_desc._format != kTargetFormat || target_desc._extent._width != 96u || target_desc._extent._height != 64u)
            {
                TextureDesc preview_desc(96u, 64u, ERenderTargetFormat::kRGBAFloat);
                preview_desc._is_linear = true;
                preview_desc._is_readable = true;
                target = RenderTexture::Create(preview_desc, "RenderGraphTextureThumbnail");
                if (target != nullptr)
                    _debug_texture_thumbnail_targets[selection._resource_name] = target;
            }
            if (target == nullptr)
                continue;
            pending.push_back({selection, source_handle, source_desc, std::move(target), source_bytes});
        }

        if (capture_all && (estimated_source_bytes > kCaptureBudgetBytes || estimated_target_bytes > kDebugTexturePreviewBudgetBytes ||
            pending.size() != selections.size()))
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_thumbnail_generation == request_generation)
            {
                _debug_texture_thumbnail_status = estimated_target_bytes > kDebugTexturePreviewBudgetBytes
                    ? "Capture All rejected: RGBA32F preview targets exceed the 64 MiB GPU budget"
                    : estimated_source_bytes > kCaptureBudgetBytes ? "Capture All rejected: source set exceeds the 64 MiB budget"
                    : std::format("Capture All incomplete: {} of {} resources are previewable", pending.size(), selections.size());
                _debug_texture_thumbnail_capture_pending = false;
            }
            return;
        }

        auto *base_blit_material = Application::Get().GetRenderDefaults()->BlitMaterial().get();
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
            const auto &source_info = RHI::GetFormatInfo(thumbnail._source_desc._format);
            material->SetVector("_DebugViewParams", Vector4f(is_depth ? 5.0f : 0.0f, 0.0f, 0.0f, source_info._is_srgb ? 1.0f : 0.0f));
            ConfigurePreviewSource(*material, thumbnail._source_desc._format);
            const f32 near_plane = cam.Near();
            const f32 far_plane = cam.Far();
            const bool depth_params_valid = std::isfinite(near_plane) && std::isfinite(far_plane) &&
                near_plane > 0.0f && far_plane > near_plane;
            material->SetVector("_DebugDepthParams", Vector4f(near_plane, far_plane,
                cam.Type() == ECameraType::kPerspective ? 1.0f : 0.0f, depth_params_valid ? 1.0f : 0.0f));
            const u16 source_view_index = 0u;
            const auto source_dimension = TextureDimensionFromPoolKey(graph.GetTextureCreateDesc(thumbnail._source_handle)._key);
            const bool source_is_array = source_dimension == ETextureDimension::kTex2DArray ||
                source_dimension == ETextureDimension::kCube || source_dimension == ETextureDimension::kCubeArray;
            const u16 blit_pass_index = DebugTexturePreviewPassIndex(thumbnail._source_desc._format, source_is_array);
            const bool added = graph.AddBoundaryPreviewPass(thumbnail._selection._pass_record_index,
                thumbnail._selection._pass_name, thumbnail._selection._access_index, thumbnail._selection._is_output,
                thumbnail._selection._resource_name, thumbnail._target.get(), material, source_view_index, blit_pass_index, 0u, 0u,
                [this, request_generation]
                {
                    std::lock_guard lock(_debug_texture_preview_mutex);
                    return _debug_texture_thumbnail_generation == request_generation;
                });
            if (added)
                published.push_back({thumbnail._selection._resource_name, thumbnail._target,
                    frame_id, request_generation});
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
                                  frame_id)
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

    void RenderGraphTextureDebugger::AppendVolumePreview(RDG::RenderGraph &graph, GraphicsContext &context, RDG::RGHandle source,
        const RHI::TextureDesc &desc, u64 generation, u64 frame_id)
    {
        DebugTextureVolumeView view;
        String pass_name, resource_name;
        u32 record, access, mip, array_slice, display, exposure, color_space;
        bool output;
        Ref<RenderTexture> preview;
        Ref<VolumeTexturePreviewPass> drawer;
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (generation != _debug_texture_preview_request_generation || _debug_texture_preview_frozen) return;
            view = _debug_texture_volume_view;
            record = _debug_texture_preview_pass_record_index; access = _debug_texture_preview_access_index;
            pass_name = _debug_texture_preview_pass_name; resource_name = _debug_texture_preview_resource_name;
            mip = _debug_texture_preview_mip_level; array_slice = _debug_texture_preview_array_slice;
            display = _debug_texture_preview_display_mode; exposure = _debug_texture_preview_exposure_index;
            color_space = _debug_texture_preview_color_space_mode; output = _debug_texture_preview_is_output;
            preview = _debug_texture_preview_texture; drawer = _debug_texture_volume_drawer;
        }
        const auto reject = [this, generation](String reason)
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (generation != _debug_texture_preview_request_generation) return;
            _debug_texture_preview_valid = false;
            _debug_texture_preview_source_frame = 0u;
            _debug_texture_preview_status = std::move(reason);
        };
        if (record == ~0u) { reject("3D preview requires an explicit pass/access Before or After boundary"); return; }
        if (!std::isfinite(view._density_scale) || view._density_scale <= 0.0f || view._density_scale > 1000.0f)
        { reject("Debug density gain must be finite and within (0, 1000]"); return; }
        if (static_cast<u32>(view._mode) > static_cast<u32>(EDebugTextureVolumeMode::kVolume) || desc._extent._width == 0u ||
            desc._extent._height == 0u || desc._extent._depth == 0u || desc._sample_count != 1u || mip >= 32u ||
            mip >= desc._mip_levels || array_slice != 0u || display > 4u || exposure > 4u || color_space > 1u ||
            !IsDebugTextureColorFormatSupported(desc._format) || !RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kSampled))
        { reject("Unsupported 3D source, display or subresource; W slices are voxel coordinates, not array layers"); return; }
        RHI::FormatCapabilities caps, target_caps;
        if (context.Device().QueryFormat(desc._format, RHI::ETextureDimension::k3D, RHI::EFormatAspect::kColor, caps) != RHI::EFormatStatus::kSuccess ||
            !caps._shader_load || context.Device().QueryFormat(RHI::EPixelFormat::kRGBA32Float,
                RHI::ETextureDimension::k2D, RHI::EFormatAspect::kColor, target_caps) != RHI::EFormatStatus::kSuccess || !target_caps._color_attachment)
        { reject("The backend cannot load this typed 3D SRV or render RGBA32F"); return; }
        const u32 width = std::max(1u, desc._extent._width >> mip), height = std::max(1u, desc._extent._height >> mip);
        const u32 depth = std::max(1u, desc._extent._depth >> mip);
        if (view._slice_x >= width || view._slice_y >= height || view._slice_z >= depth)
        { reject("Selected voxel coordinate is outside the source mip"); return; }
        const bool plane = IsDebugTextureVolumePlane(view._mode);
        const auto kind = GetDebugTextureSampleKind(desc._format);
        const auto semantic = graph.GetTextureDebugSemantic(source);
        if (!plane && (kind != EDebugTextureSampleKind::kFloat || !caps._sampled || !caps._filterable))
        { reject("Orbit slices and volume require filterable float/normalized sources; use typed XYZ planes for integers"); return; }
        if (view._mode == EDebugTextureVolumeMode::kVolume && semantic != EVolumeTextureAlphaInterpretation::kDensity)
        { reject(semantic == EVolumeTextureAlphaInterpretation::kAccumulatedTransmittance ?
            "Volume unavailable: accumulated radiance/transmittance is already integrated; use raw slices" :
            "Volume unavailable: the producer did not declare density; use raw slices"); return; }
        const u32 axis = plane ? static_cast<u32>(view._mode) : 2u;
        const u32 target_width = plane ? (axis == 0u ? height : width) : view._view_width;
        const u32 target_height = plane ? (axis == 2u ? height : depth) : view._view_height;
        const u64 payload = static_cast<u64>(target_width) * target_height * (plane ? 16u : 24u);
        if (target_width == 0u || target_height == 0u || target_width > 0xFFFFu || target_height > 0xFFFFu || payload > kDebugTexturePreviewBudgetBytes)
        { reject("3D preview color/depth payload exceeds the 64 MiB budget or target limits"); return; }
        // Existing Texture3D per-mip full-volume views expose the selected mip at Load/SampleLevel LOD zero.
        // Binding a whole-chain main SRV here would silently transition unrelated mips and break exact state restoration.
        const u64 selector = static_cast<u64>(desc._mip_levels) * desc._extent._depth + mip;
        if (selector >= 9999u) { reject("3D mip view exceeds the legacy selector range"); return; }
        std::function<void(Texture *, CommandBuffer *)> draw;
        Ref<RenderTexture> depth_target;
        static constexpr f32 kExposureStops[] = {-4.0f, -2.0f, 0.0f, 2.0f, 4.0f};
        const auto &info = RHI::GetFormatInfo(desc._format);
        const Vector4f params(static_cast<f32>(display), kExposureStops[exposure], static_cast<f32>(color_space), info._is_srgb ? 1.0f : 0.0f);
        if (plane)
        {
            const auto current = preview ? preview->GetPhysicalTextureDesc() : RHI::TextureDesc{};
            if (!preview || current._extent._width != target_width || current._extent._height != target_height)
            {
                TextureDesc target(static_cast<u16>(target_width), static_cast<u16>(target_height), ERenderTargetFormat::kRGBAFloat);
                target._is_linear = true;
                preview = RenderTexture::Create(target, "RenderGraphVolumePlanePreview");
            }
            // Owner construction prepared the canonical handle. Recording only borrows this exact published version.
            const auto shader = _debug_texture_volume_plane_shader_handle.ResolveMutableSnapshot();
            if (!_debug_texture_volume_plane_material && shader)
            {
                _debug_texture_volume_plane_material = MakeRef<Material>(shader.get(), "Runtime/VolumePlanePreview");
            }
            auto material = _debug_texture_volume_plane_material ? _debug_texture_volume_plane_material->CreateInstance() : Ref<Material>{};
            const u16 pass = kind == EDebugTextureSampleKind::kFloat ? 0u : kind == EDebugTextureSampleKind::kUint ? 1u : 2u;
            if (!material || !material->IsReadyForDraw(pass)) { reject("3D plane shader variant is pending or unavailable"); return; }
            ConfigurePreviewSource(*material, desc._format);
            material->SetVector("_DebugViewParams", params);
            const u32 coordinate = axis == 0u ? view._slice_x : axis == 1u ? view._slice_y : view._slice_z;
            material->SetVector("_DebugVolumeParams", Vector4f(static_cast<f32>(axis), static_cast<f32>(coordinate), 0, 0));
            const char *binding = kind == EDebugTextureSampleKind::kFloat ? "_DebugVolumeFloat" :
                kind == EDebugTextureSampleKind::kUint ? "_DebugVolumeUint" : "_DebugVolumeSint";
            draw = [preview, material, binding, pass, selector](Texture *texture, CommandBuffer *cmd)
            {
                cmd->SetRenderTarget(preview.get());
                cmd->SetGlobalTexture(binding, texture, static_cast<u16>(selector));
                cmd->DrawFullScreenQuad(material.get(), pass);
            };
        }
        else
        {
            if (!drawer) drawer = MakeRef<VolumeTexturePreviewPass>();
            drawer->_view_size = Vector2Int(target_width, target_height);
            drawer->_camera_pos = view._camera_position;
            drawer->_slice_x = (view._slice_x + 0.5f) / width;
            drawer->_slice_y = (view._slice_y + 0.5f) / height;
            drawer->_slice_z = (view._slice_z + 0.5f) / depth;
            drawer->_is_slice_mode = view._mode == EDebugTextureVolumeMode::kOrbitSlices;
            drawer->_alpha_interpretation = semantic;
            drawer->_debug_display = true;
            drawer->_debug_view_params = params;
            drawer->_density_scale = view._density_scale;
            drawer->_slice_mat->EnableKeyword(drawer->_is_slice_mode ? "_DrawMode_Slice" : "_DrawMode_Volume");
            drawer->_slice_mat->DisableKeyword(drawer->_is_slice_mode ? "_DrawMode_Volume" : "_DrawMode_Slice");
            if (!drawer->PreparePreview(desc)) { reject(drawer->Status()); return; }
            if (!drawer->_slice_mat->IsReadyForDraw(0u)) { reject("3D projection shader variant is pending or unavailable"); return; }
            preview = drawer->_color_buffer; depth_target = drawer->_depth_buffer;
            draw = drawer->CreateDrawCallback(static_cast<u16>(selector), 0u);
        }
        const auto current = [this, generation]
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            return generation == _debug_texture_preview_request_generation && !_debug_texture_preview_frozen;
        };
        const u64 frame = frame_id;
        auto publish_draw = [this, draw, current, generation, frame](Texture *texture, CommandBuffer *cmd)
        {
            if (!current() || !draw) return;
            draw(texture, cmd);
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (generation != _debug_texture_preview_request_generation) return;
            _debug_texture_preview_valid = true;
            _debug_texture_preview_source_frame = frame;
            _debug_texture_preview_status = "Live 3D projection from the selected compiled access boundary";
        };
        const bool added = graph.AddBoundaryTextureObserver(record, pass_name, access, output, resource_name, mip,
            preview, depth_target, std::move(publish_draw), current);
        if (!added) { reject("The selected 3D access is missing, discarded, uninitialized or outside its declared mip range"); return; }
        std::lock_guard lock(_debug_texture_preview_mutex);
        if (generation != _debug_texture_preview_request_generation) return;
        _debug_texture_preview_texture = std::move(preview);
        _debug_texture_volume_drawer = std::move(drawer);
        _debug_texture_preview_status = "Waiting for the selected 3D access boundary";
    }

    void RenderGraphTextureDebugger::AppendDebugTexturePreviewPass(const Camera &cam, u64 current_view_id, RDG::RenderGraph &graph,
        GraphicsContext &context, u64 frame_id)
    {
        u64 view_id = 0u;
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
            view_id = _debug_texture_preview_view_id;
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
        if (resource_name.empty() || view_id != current_view_id)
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
        if (source_desc._dimension == RHI::ETextureDimension::k3D)
        {
            AppendVolumePreview(graph, context, source_handle, source_desc, request_generation, frame_id);
            return;
        }
        Material *base_blit_material = Application::Get().GetRenderDefaults()->BlitMaterial().get();
        if (base_blit_material == nullptr)
            return;

        const bool source_is_depth = RHI::HasAnyFlags(RHI::GetFormatInfo(source_desc._format)._aspects,
                                                       RHI::EFormatAspect::kDepth);
        const bool depth_format_supported = source_desc._format == RHI::EPixelFormat::kD16Unorm ||
            source_desc._format == RHI::EPixelFormat::kD24UnormS8Uint ||
            source_desc._format == RHI::EPixelFormat::kD32Float ||
            source_desc._format == RHI::EPixelFormat::kD32FloatS8Uint;
        const bool color_format_supported = IsDebugTextureColorFormatSupported(source_desc._format);
        if (source_desc._dimension != RHI::ETextureDimension::k2D || source_desc._sample_count != 1u ||
            source_desc._mip_levels == 0u || mip_level >= source_desc._mip_levels || array_slice >= source_desc._array_layers ||
            (!color_format_supported && !(source_is_depth && depth_format_supported)) ||
            !RHI::HasAnyFlags(source_desc._usage, RHI::ETextureUsage::kSampled) ||
            source_desc._extent._width > 0xFFFFu || source_desc._extent._height > 0xFFFFu)
            return;
        if ((!source_is_depth && display_mode > 4u) || (source_is_depth && (display_mode < 5u || display_mode > 6u)) ||
            exposure_index > 4u || color_space_mode > 1u)
            return;
        const auto source_dimension = TextureDimensionFromPoolKey(graph.GetTextureCreateDesc(source_handle)._key);
        const bool source_is_array = source_dimension == ETextureDimension::kTex2DArray ||
            source_dimension == ETextureDimension::kCube || source_dimension == ETextureDimension::kCubeArray;
        const u16 blit_pass_index = DebugTexturePreviewPassIndex(source_desc._format, source_is_array);
        const char *source_binding = DebugTexturePreviewBinding(source_desc._format, source_is_array);
        const bool typed_binding = GetDebugTextureSampleKind(source_desc._format) != EDebugTextureSampleKind::kFloat || source_is_array;

        const u64 source_view_index_value = static_cast<u64>(source_desc._mip_levels) * array_slice + mip_level;
        if (source_view_index_value >= 9999u)
            return;
        const u16 source_view_index = static_cast<u16>(source_view_index_value);

        RHI::FormatCapabilities source_caps;
        RHI::FormatCapabilities preview_caps;
        const RHI::EFormatAspect source_aspect = source_is_depth ? RHI::EFormatAspect::kDepth : RHI::EFormatAspect::kColor;
        if (context.Device().QueryFormat(source_desc._format, RHI::ETextureDimension::k2D,
                                             source_aspect, source_caps) != RHI::EFormatStatus::kSuccess ||
            !source_caps._shader_load ||
            context.Device().QueryFormat(RHI::EPixelFormat::kRGBA32Float,
                                             RHI::ETextureDimension::k2D,
                                             RHI::EFormatAspect::kColor, preview_caps) != RHI::EFormatStatus::kSuccess ||
            !preview_caps._color_attachment)
            return;

        constexpr auto kPreviewFormat = ERenderTargetFormat::kRGBAFloat;
        constexpr auto kPreviewRhiFormat = RHI::EPixelFormat::kRGBA32Float;
        const u32 preview_width = std::max(1u, source_desc._extent._width >> mip_level);
        const u32 preview_height = std::max(1u, source_desc._extent._height >> mip_level);
        const u64 preview_bytes = static_cast<u64>(preview_width) * preview_height * 4u * sizeof(f32);
        if (preview_bytes > kDebugTexturePreviewBudgetBytes)
            return;
        TextureDesc preview_desc(static_cast<u16>(preview_width), static_cast<u16>(preview_height), kPreviewFormat);
        preview_desc._is_linear = true;
        preview_desc._is_readable = true;
        Ref<RenderTexture> preview;
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            preview = _debug_texture_preview_texture;
        }
        const auto current_desc = preview != nullptr ? preview->GetPhysicalTextureDesc() : RHI::TextureDesc{};
        if (preview == nullptr || current_desc._extent._width != preview_width ||
            current_desc._extent._height != preview_height || current_desc._format != kPreviewRhiFormat)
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
        const auto &source_info = RHI::GetFormatInfo(source_desc._format);
        const bool source_is_srgb = source_info._is_srgb;
        blit_material->SetVector("_DebugViewParams", Vector4f(static_cast<f32>(display_mode),
            kExposureStops[exposure_index], static_cast<f32>(color_space_mode), source_is_srgb ? 1.0f : 0.0f));
        blit_material->SetVector("_DebugDepthParams", Vector4f(camera_near, camera_far,
            cam.Type() == ECameraType::kPerspective ? 1.0f : 0.0f, has_depth_linearization ? 1.0f : 0.0f));
        ConfigurePreviewSource(*blit_material, source_desc._format);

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
        RDG::PassDesc preview_pass_desc;
        preview_pass_desc._is_debugger_internal = true;
        graph.AddPass("RenderGraphTextureDebuggerPreview", preview_pass_desc,
            [source_handle, preview_target_handle, mip_level, array_slice](RDG::RenderGraphBuilder &builder)
            {
                builder.ReadRange(source_handle, EResourceUsage::kReadSRV, mip_level, 1u, array_slice, 1u);
                (void)builder.Write(preview_target_handle, EResourceUsage::kWriteRTV);
            },
            [this, source_handle, preview_target_handle, blit_material, preview, request_generation,
             source_view_index, blit_pass_index, source_binding, typed_binding]
            (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &)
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
                if (typed_binding)
                {
                    cmd->SetRenderTarget(target_texture);
                    cmd->SetGlobalTexture(source_binding, source_texture, source_view_index);
                    cmd->DrawFullScreenQuad(blit_material.get(), blit_pass_index);
                }
                else
                    cmd->Blit(source_texture, target_texture, source_view_index, RenderTexture::kMainRTVIndex, blit_material.get(), blit_pass_index);
            });
        {
            std::lock_guard lock(_debug_texture_preview_mutex);
            if (_debug_texture_preview_request_generation == request_generation)
                _debug_texture_preview_valid = true;
        }
    }
}
