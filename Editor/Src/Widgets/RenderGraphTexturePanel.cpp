#include "Widgets/RenderGraphTexturePanel.h"
#include "Editors/TexturePreviewWidget.h"
#include "Framework/Common/Input.h"
#include "Common/EditorStyle.h"

#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderGraph/DebugTexturePreviewTypes.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/FrameDebugger/FrameCapture.h"
#include "Widgets/GraphicsAnalyzerPreviewState.h"
#include "Widgets/GraphicsAnalyzerSummaryText.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Element/UITableElement.h"
#include "UI/UISlot.h"
#include "UI/UIRenderer.h"

#include <format>
#include <cctype>
#include <algorithm>
#include <stdexcept>
#include <charconv>

namespace Ailu::Editor
{
    namespace
    {
        const Vector3f kDefaultVolumeCamera(-1.25f, 0.845f, 1.87f);
        constexpr std::array<f32, 4> kVolumeDensityScales{1.0f, 10.0f, 100.0f, 1000.0f};

        Render::Renderer *PreviewRenderer()
        {
            auto *pipeline = Render::RenderPipeline::Instance();
            return pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
        }
    }

    class RenderGraphTexturePanel::ResourceTableDataSource final : public UI::TableDataSource
    {
    public:
        struct BufferRow
        {
            Render::RDG::RGHandle _handle{};
            String _name;
            bool _is_imported = false;
        };
        struct VisibleRow
        {
            u32 _index = 0u;
            bool _is_texture = true;
        };

        void SetSnapshot(Render::RDG::RenderGraphDebugSnapshot snapshot)
        {
            _frame_index = snapshot._frame_index;
            _view_id = snapshot._view_id;
            _camera_name = snapshot._camera_name;
            _buffers.clear();
            const auto physical_textures = snapshot._textures;
            for (const auto &pass : snapshot._passes)
                for (const auto &access : pass._accesses)
                {
                    if (!access._is_texture)
                    {
                        if (std::none_of(_buffers.begin(), _buffers.end(), [&access](const auto &buffer) { return buffer._handle == access._handle; }))
                            _buffers.push_back({access._handle, access._resource_name, access._is_imported});
                        continue;
                    }
                    if (std::any_of(snapshot._textures.begin(), snapshot._textures.end(), [&access](const auto &texture)
                        { return texture._handle == access._handle; }))
                        continue;
                    const auto physical = std::find_if(physical_textures.begin(), physical_textures.end(), [&access](const auto &texture)
                        { return texture._handle._id == access._handle._id; });
                    if (physical == physical_textures.end())
                        continue;
                    auto version = *physical;
                    version._handle = access._handle;
                    snapshot._textures.emplace_back(std::move(version));
                }
            _snapshot = std::move(snapshot);
            RebuildVisibleRows();
        }

        void SetSearch(String query) { _search = std::move(query); RebuildVisibleRows(); }
        void SetCaptureContext(bool captured, Ref<const Render::FrameDebugger::FrameCapture> capture)
        {
            _captured = captured;
            _capture = std::move(capture);
            _capture_statuses.clear();
        }
        bool RefreshCaptureStatus()
        {
            Vector<Render::FrameDebugger::ECapturedTextureStatus> statuses;
            if (_captured && _capture != nullptr)
                for (const auto &slot : _capture->CapturedImages()) statuses.emplace_back(slot->Snapshot()._status);
            if (statuses == _capture_statuses) return false;
            _capture_statuses = std::move(statuses);
            return true;
        }
        u64 FrameIndex() const { return _frame_index; }
        u64 ViewId() const { return _view_id; }
        const String &CameraName() const { return _camera_name; }
        const Render::RDG::RenderGraphDebugSnapshot &Snapshot() const { return _snapshot; }
        i32 GetRowCount() const override { return static_cast<i32>(_visible_rows.size()); }

        const Render::RDG::RenderGraphTextureSnapshot *GetTexture(i32 row) const
        {
            if (row < 0 || row >= static_cast<i32>(_visible_rows.size()) || !_visible_rows[static_cast<u32>(row)]._is_texture)
                return nullptr;
            return &_snapshot._textures[_visible_rows[static_cast<u32>(row)]._index];
        }
        const BufferRow *GetBuffer(i32 row) const
        {
            if (row < 0 || row >= static_cast<i32>(_visible_rows.size()) || _visible_rows[static_cast<u32>(row)]._is_texture)
                return nullptr;
            return &_buffers[_visible_rows[static_cast<u32>(row)]._index];
        }
        Render::RDG::RGHandle GetHandle(i32 row) const
        {
            if (const auto *texture = GetTexture(row); texture != nullptr) return texture->_handle;
            if (const auto *buffer = GetBuffer(row); buffer != nullptr) return buffer->_handle;
            return {};
        }
        String ResourceName(Render::RDG::RGHandle handle) const
        {
            for (const auto &texture : _snapshot._textures) if (texture._handle == handle) return texture._name;
            for (const auto &buffer : _buffers) if (buffer._handle == handle) return buffer._name;
            return {};
        }
        bool ContainsHandle(Render::RDG::RGHandle handle) const
        {
            return std::any_of(_snapshot._textures.begin(), _snapshot._textures.end(), [handle](const auto &texture) { return texture._handle == handle; }) ||
                std::any_of(_buffers.begin(), _buffers.end(), [handle](const auto &buffer) { return buffer._handle == handle; });
        }

        String GetCellText(i32 row, i32 column) const override
        {
            if (const auto *buffer = GetBuffer(row); buffer != nullptr)
            {
                switch (column)
                {
                case 0: return std::format("{}  [{} v{}]", buffer->_name, buffer->_handle._id, buffer->_handle._version);
                case 1: return buffer->_is_imported ? "Imported buffer" : "Transient buffer";
                case 2: return "Unavailable";
                case 3: return "Unavailable";
                case 4: return "Buffer metadata";
                default: return {};
                }
            }
            const auto *texture_ptr = GetTexture(row);
            if (texture_ptr == nullptr)
                return {};
            const auto &texture = *texture_ptr;
            const auto &desc = texture._physical_desc;
            switch (column)
            {
            case 0: return std::format("{}  [{} v{}]", texture._name, texture._handle._id, texture._handle._version);
            case 1: return texture._is_imported ? "Imported" : "Transient";
            case 2:
                return texture._has_physical_desc
                    ? std::format("{} × {} × {}", desc._extent._width, desc._extent._height, desc._extent._depth)
                    : texture._is_allocated ? "Description unavailable" : "Not allocated";
            case 3:
                return texture._has_physical_desc
                    ? RHI::GetFormatInfo(desc._format)._name : "—";
            case 4:
            {
                if (_captured && (_capture == nullptr ||
                    _capture->Options()._output_mode == Render::FrameDebugger::EFrameCaptureOutputMode::kMetadataOnly))
                    return "Metadata only";
                if (!texture._has_physical_desc) return "Description unavailable";
                if (_captured)
                {
                    using namespace Render::FrameDebugger;
                    u32 ready_count = 0u, pending_count = 0u, unavailable_count = 0u;
                    ECapturedTextureStatus unavailable_status = ECapturedTextureStatus::kNotFound;
                    for (const auto &slot : _capture->CapturedImages())
                    {
                        const auto result = slot->Snapshot();
                        const auto &identity = result._identity;
                        if (identity._capture_revision != _capture->Statistics()._capture_revision ||
                            identity._frame_index != _snapshot._frame_index || identity._view_id != _snapshot._view_id ||
                            identity._graph_execution_id != _snapshot._execution_id || identity._resource_handle != texture._handle)
                            continue;
                        if (result._status == ECapturedTextureStatus::kReady) ++ready_count;
                        else if (result._status == ECapturedTextureStatus::kPending) ++pending_count;
                        else { ++unavailable_count; unavailable_status = result._status; }
                    }
                    if (ready_count != 0u || pending_count != 0u)
                        return std::format("{} ready / {} pending / {} unavailable", ready_count, pending_count, unavailable_count);
                    if (unavailable_count != 0u) return std::format("{} ({})", CapturedTextureImage::StatusName(unavailable_status), unavailable_count);
                    if (!CapturedTextureImage::SupportsFormat(desc._format)) return "Not retained: unsupported format";
                    if (desc._dimension != RHI::ETextureDimension::k2D && desc._dimension != RHI::ETextureDimension::k3D)
                        return "Not retained: unsupported dimension";
                    if (desc._sample_count != 1u) return "Not retained: unsupported MSAA";
                    return "Not retained";
                }
                if (!texture._is_allocated) return "Not allocated";
                if (NameCount(texture._name) > 1u) return "Select pass boundary";
                if (desc._dimension != RHI::ETextureDimension::k2D && desc._dimension != RHI::ETextureDimension::k3D) return "Unsupported dimension";
                if (desc._sample_count != 1u) return "Unsupported MSAA";
                const bool is_depth = RHI::HasAnyFlags(RHI::GetFormatInfo(desc._format)._aspects, RHI::EFormatAspect::kDepth);
                const bool depth_supported = desc._format == RHI::EPixelFormat::kD16Unorm ||
                    desc._format == RHI::EPixelFormat::kD24UnormS8Uint || desc._format == RHI::EPixelFormat::kD32Float ||
                    desc._format == RHI::EPixelFormat::kD32FloatS8Uint;
                if (is_depth && !depth_supported) return "Unsupported depth format";
                if (!is_depth && !Render::IsDebugTextureColorFormatSupported(desc._format))
                    return "Unsupported format";
                if (!RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kSampled)) return "Not sampleable";
                return "Previewable";
            }
            default: return {};
            }
        }

        u32 NameCount(StringView name) const
        {
            Vector<u32> ids;
            for (const auto &texture : _snapshot._textures)
                if (texture._name == name && texture._name != "RenderGraphTextureDebuggerPreview" &&
                    std::find(ids.begin(), ids.end(), texture._handle._id) == ids.end())
                    ids.emplace_back(texture._handle._id);
            return static_cast<u32>(ids.size());
        }

    private:
        const String &RowName(const VisibleRow &row) const
        {
            return row._is_texture ? _snapshot._textures[row._index]._name : _buffers[row._index]._name;
        }
        Render::RDG::RGHandle RowHandle(const VisibleRow &row) const
        {
            return row._is_texture ? _snapshot._textures[row._index]._handle : _buffers[row._index]._handle;
        }
        void RebuildVisibleRows()
        {
            _visible_rows.clear();
            String folded_search = _search;
            std::transform(folded_search.begin(), folded_search.end(), folded_search.begin(),
                [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
            const auto append = [this, &folded_search](VisibleRow row)
            {
                String name = RowName(row);
                if (name == "RenderGraphTextureDebuggerPreview") return;
                std::transform(name.begin(), name.end(), name.begin(), [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
                if (name.find(folded_search) != String::npos) _visible_rows.push_back(row);
            };
            for (u32 index = 0u; index < _snapshot._textures.size(); ++index) append({index, true});
            for (u32 index = 0u; index < _buffers.size(); ++index) append({index, false});
            std::stable_sort(_visible_rows.begin(), _visible_rows.end(), [this](const auto &lhs, const auto &rhs)
            {
                if (RowName(lhs) != RowName(rhs)) return RowName(lhs) < RowName(rhs);
                const auto lhs_handle = RowHandle(lhs), rhs_handle = RowHandle(rhs);
                return lhs_handle._id != rhs_handle._id ? lhs_handle._id < rhs_handle._id : lhs_handle._version < rhs_handle._version;
            });
        }
        Render::RDG::RenderGraphDebugSnapshot _snapshot;
        Vector<BufferRow> _buffers;
        Vector<VisibleRow> _visible_rows;
        String _search;
        String _camera_name;
        u64 _frame_index = 0u;
        u64 _view_id = 0u;
        bool _captured = false;
        Ref<const Render::FrameDebugger::FrameCapture> _capture;
        Vector<Render::FrameDebugger::ECapturedTextureStatus> _capture_statuses;
    };

    class RenderGraphTexturePanel::PassAccessTableDataSource final : public UI::TableDataSource
    {
    public:
        struct Row
        {
            String _pass_name;
            String _resource_name;
            Render::EResourceUsage _usage = Render::EResourceUsage::kNone;
            Render::RDG::RGHandle _handle{};
            u32 _pass_ordinal = 0u;
            u32 _sorted_index = 0u;
            u32 _record_index = 0u;
            u32 _access_index = 0u;
            u32 _mip_level = 0u;
            u32 _mip_count = 1u;
            u32 _array_slice = 0u;
            u32 _array_slice_count = 1u;
            bool _all_sub_resources = true;
            bool _is_output = false;
            bool _is_imported = false;
            bool _has_producer = false;
            bool _is_allocated = false;
            Render::ELoadStoreAction _store = Render::ELoadStoreAction::kStore;
        };

        void SetSnapshot(const Render::RDG::RenderGraphDebugSnapshot &snapshot, Render::RDG::RGHandle handle = {})
        {
            _rows.clear();
            for (const auto &pass: snapshot._passes)
            {
                for (const auto &access: pass._accesses)
                {
                    if (handle.IsValid() && !(access._handle == handle))
                        continue;
                    Row row;
                    row._pass_name = pass._name;
                    row._pass_ordinal = pass._name_ordinal;
                    row._sorted_index = pass._sorted_index;
                    row._record_index = pass._record_index;
                    row._handle = access._handle;
                    row._resource_name = access._resource_name;
                    row._usage = access._access._usage;
                    row._access_index = access._access_index;
                    row._mip_level = access._access._mip_level;
                    row._mip_count = access._access._mip_count;
                    row._array_slice = access._access._array_slice;
                    row._array_slice_count = access._access._array_slice_count;
                    row._all_sub_resources = access._access._all_sub_resources;
                    row._is_output = access._is_output;
                    row._is_imported = access._is_imported;
                    row._has_producer = access._has_producer;
                    row._is_allocated = access._is_allocated;
                    row._store = access._access._store;
                    _rows.emplace_back(std::move(row));
                }
            }
        }

        i32 GetRowCount() const override { return static_cast<i32>(_rows.size()); }
        const Row *GetRow(i32 row) const
        {
            return row >= 0 && row < static_cast<i32>(_rows.size()) ? &_rows[static_cast<u32>(row)] : nullptr;
        }

        String GetCellText(i32 row_index, i32 column) const override
        {
            if (row_index < 0 || row_index >= static_cast<i32>(_rows.size()))
                return {};
            const auto &row = _rows[static_cast<u32>(row_index)];
            switch (column)
            {
            case 0: return std::format("{}[{}]", row._pass_name, row._pass_ordinal);
            case 1: return row._is_output ? "After" : "Before";
            case 2: return UsageName(row._usage);
            case 3: return std::format("v{}", row._handle._version);
            case 4:
                return row._all_sub_resources
                    ? "All" : std::format("mip {} +{} / slice {} +{}", row._mip_level, row._mip_count,
                                           row._array_slice, row._array_slice_count);
            case 5:
                if (!row._is_allocated) return "Not allocated";
                if (row._is_output && row._store == Render::ELoadStoreAction::kNotCare) return "Discarded after pass";
                if (!row._is_output && !row._has_producer && !row._is_imported) return "No producer";
                return "Content available";
            default: return {};
            }
        }

    private:
        static String UsageName(Render::EResourceUsage usage)
        {
            String result;
            const auto append = [&result, usage](Render::EResourceUsage flag, const char *name)
            {
                if ((usage & flag) == Render::EResourceUsage::kNone)
                    return;
                if (!result.empty()) result += " | ";
                result += name;
            };
            append(Render::EResourceUsage::kReadSRV, "ReadSRV");
            append(Render::EResourceUsage::kWriteUAV, "WriteUAV");
            append(Render::EResourceUsage::kWriteRTV, "WriteRTV");
            append(Render::EResourceUsage::kDSV, "DSV");
            append(Render::EResourceUsage::kCopySrc, "CopySrc");
            append(Render::EResourceUsage::kCopyDst, "CopyDst");
            append(Render::EResourceUsage::kVertexBuffer, "VertexBuffer");
            append(Render::EResourceUsage::kIndirectArgument, "IndirectArgument");
            return result.empty() ? "None" : result;
        }

        Vector<Row> _rows;
    };

    RenderGraphTexturePanel::RenderGraphTexturePanel(Ref<GraphicsAnalyzerPreviewState> state, bool standalone)
        : _preview_state(std::move(state)), _standalone(standalone)
    {
        _volume_view._camera_position = kDefaultVolumeCamera;
        _volume_view._density_scale = 100.0f;
        _root = MakeRef<UI::Border>();
        _root->Thickness(0.0f);
        _root->Name("FrameAnalysis.Resources");
        _data_source = MakeScope<ResourceTableDataSource>();
        _access_data_source = MakeScope<PassAccessTableDataSource>();
        BuildUI();
        UpdateControlState();
    }

    RenderGraphTexturePanel::~RenderGraphTexturePanel()
    {
        _lifetime.reset();
        _selection_callback = {};
        _subresource_callback = {};
        _resource_table->SetDataSource(nullptr);
        _access_table->SetDataSource(nullptr);
        ReleasePreview();
        _root->ClearChildren();
    }

    bool RenderGraphTexturePanel::OwnsPreview() const
    {
        return _preview_state != nullptr && _root != nullptr && _preview_state->IsOwner(_root->HashCode());
    }

    void RenderGraphTexturePanel::RefreshOwnership()
    {
        if (_preview_state == nullptr || _owner_revision == _preview_state->Revision())
            return;
        const bool owns_preview = OwnsPreview();
        if (_had_ownership && !owns_preview)
        {
            _is_frozen = false;
            ClearLocalPreview();
        }
        _owner_revision = _preview_state->Revision();
        _had_ownership = owns_preview;
        UpdateControlState();
    }

    void RenderGraphTexturePanel::ResetOwnedRequests()
    {
        if (!OwnsPreview())
            return;
        if (auto *renderer = PreviewRenderer(); renderer != nullptr)
        {
            renderer->SetDebugTexturePreviewFrozen(false);
            renderer->SetDebugTexturePreviewRequest(0u, {});
            renderer->SetDebugTextureThumbnailRequests(0u, {});
        }
    }

    void RenderGraphTexturePanel::CancelOwnedThumbnails()
    {
        if (!OwnsPreview())
            return;
        if (auto *renderer = PreviewRenderer(); renderer != nullptr)
            renderer->SetDebugTextureThumbnailRequests(0u, {});
    }

    bool RenderGraphTexturePanel::ClaimPreview()
    {
        if (!_active || _captured || _preview_state == nullptr || !_preview_state->Claim(_root->HashCode()))
            return false;
        if (!_had_ownership || _owner_revision != _preview_state->Revision())
        {
            ClearLocalPreview();
            _is_frozen = false;
            ResetOwnedRequests();
        }
        _had_ownership = true;
        _owner_revision = _preview_state->Revision();
        UpdateControlState();
        return true;
    }

    void RenderGraphTexturePanel::ClearLocalPreview()
    {
        if (_preview_widget != nullptr)
            _preview_widget->SetTexture(nullptr);
        _preview_texture = nullptr;
        _captured_preview_texture = nullptr;
        _captured_texture_cache.clear();
        _captured_upload_failures.clear();
        _captured_gpu_payload_bytes = 0u;
        _captured_cache_display_mode = ~0u;
        _volume_source_pixels = nullptr;
        _volume_plane_pixels = nullptr;
        _volume_orbit.EndOrbit();
        _volume_orbit_dragging = false;
        ResetPixelPick();
        _thumbnail_images.clear();
        _thumbnail_labels.clear();
        _thumbnail_texture_refs.clear();
        if (_thumbnail_content != nullptr && !_thumbnail_content->GetChildren().empty())
            _thumbnail_content->ClearChildren();
        _capture_all_pending = false;
    }

    void RenderGraphTexturePanel::ReleasePreview()
    {
        if (OwnsPreview())
        {
            ResetOwnedRequests();
            _preview_state->Release(_root->HashCode());
        }
        _had_ownership = false;
        _is_frozen = false;
        ClearLocalPreview();
        UpdateControlState();
    }

    void RenderGraphTexturePanel::SetActive(bool active)
    {
        if (_active == active)
            return;
        _active = active;
        _status_text->SetSummaryActive(active);
        _pixel_pick_text->SetSummaryActive(active);
        if (!active)
        {
            _focused = false;
            ReleasePreview();
        }
        UpdateControlState();
    }

    void RenderGraphTexturePanel::SetFocused(bool focused)
    {
        if (_focused == focused)
            return;
        _focused = focused;
        if (focused && ClaimPreview())
        {
            ApplyPreviewRequest();
            UpdateThumbnailRequests();
        }
    }

    void RenderGraphTexturePanel::UpdateControlState()
    {
        if (_freeze_button == nullptr)
            return;
        const bool live = _active && !_captured;
        const bool editable = !_is_frozen;
        _freeze_button->SetText(_is_frozen ? "Live" : "Freeze");
        _freeze_button->SetInteractiveEnabled(live);
        _search_input->SetInteractiveEnabled(editable);
        _source_dropdown->SetInteractiveEnabled(editable && _standalone && !_captured);
        const auto *texture = SelectedTexture();
        _mip_dropdown->SetInteractiveEnabled(_active && editable && texture != nullptr);
        _slice_dropdown->SetInteractiveEnabled(_active && editable && texture != nullptr && !IsVolumeTexture());
        _display_mode_dropdown->SetInteractiveEnabled(_active && editable && texture != nullptr && (live || _captured_preview_texture != nullptr));
        const bool is_depth = texture != nullptr && texture->_has_physical_desc &&
            RHI::HasAnyFlags(RHI::GetFormatInfo(texture->_physical_desc._format)._aspects, RHI::EFormatAspect::kDepth);
        _exposure_dropdown->SetInteractiveEnabled(live && editable && texture != nullptr && !is_depth);
        _color_space_dropdown->SetInteractiveEnabled(live && editable && texture != nullptr && !is_depth);
        _thumbnail_button->SetInteractiveEnabled(live && editable && !IsVolumeTexture());
        _all_realtime_button->SetInteractiveEnabled(live && editable && !IsVolumeTexture());
        _capture_all_button->SetInteractiveEnabled(live && editable && !IsVolumeTexture());
        _pin_button->SetInteractiveEnabled(live && editable);
        _resource_table->SetInteractiveEnabled(editable);
        _access_table->SetInteractiveEnabled(editable);
        const bool preview_available = _captured ? _captured_preview_texture != nullptr && _captured_preview_texture->IsReady()
            : live && OwnsPreview() && _preview_texture != nullptr;
        _fit_button->SetInteractiveEnabled(_active && preview_available);
        _one_to_one_button->SetInteractiveEnabled(_active && preview_available);
        UpdateVolumeControls();
    }

    bool RenderGraphTexturePanel::IsVolumeTexture() const
    {
        const auto *texture = SelectedTexture();
        return texture != nullptr && texture->_has_physical_desc && texture->_physical_desc._dimension == RHI::ETextureDimension::k3D;
    }

    bool RenderGraphTexturePanel::IsVolumeProjection() const
    {
        return IsVolumeTexture() && (_volume_view._mode == Render::EDebugTextureVolumeMode::kOrbitSlices ||
            _volume_view._mode == Render::EDebugTextureVolumeMode::kVolume);
    }

    void RenderGraphTexturePanel::InvalidateVolumePlane()
    {
        _volume_plane_pixels = nullptr;
        _preview_widget->SetTexture(nullptr);
        _captured_preview_texture = nullptr;
        _captured_texture_cache.clear();
        _captured_upload_failures.clear();
        _captured_gpu_payload_bytes = 0u;
        _captured_cache_display_mode = ~0u;
        ResetPixelPick();
    }

    void RenderGraphTexturePanel::SetVolumeIndex(u32 axis, const String &text)
    {
        if (_setting_selection || axis >= 3u || _is_frozen || !IsVolumeTexture()) return;
        u32 value = 0u;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) return;
        value = std::min(value, _volume_extent[axis] - 1u);
        u32 *indices[] = {&_volume_view._slice_x, &_volume_view._slice_y, &_volume_view._slice_z};
        if (*indices[axis] == value) return;
        if (!_captured && !ClaimPreview()) return;
        *indices[axis] = value;
        InvalidateVolumePlane();
        ApplyPreviewRequest();
        UpdateVolumeControls();
    }

    void RenderGraphTexturePanel::UpdateVolumeControls()
    {
        if (_volume_controls == nullptr) return;
        const bool volume = IsVolumeTexture();
        _volume_controls->SetVisibility(volume ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
        if (!volume)
        {
            _volume_initialized = false;
            if (_volume_projection_active) _volume_orbit.EndOrbit();
            _volume_orbit_dragging = false;
            _volume_projection_active = false;
            _preview_widget->SetNavigationEnabled(true);
            return;
        }
        const auto *texture = SelectedTexture();
        const auto &desc = texture->_physical_desc;
        if (_thumbnails_active)
        {
            _thumbnails_active = false;
            _all_thumbnails_realtime = false;
            _capture_all_pending = false;
            _thumbnail_button->SetText("Thumbnails");
            _thumbnail_scroll->SetVisible(false);
            _preview_widget->SetVisible(true);
            CancelOwnedThumbnails();
            _thumbnail_images.clear();
            _thumbnail_labels.clear();
            _thumbnail_texture_refs.clear();
            _thumbnail_content->ClearChildren();
        }
        _volume_extent = {desc._extent._width, desc._extent._height, desc._extent._depth};
        for (u32 mip = 0u; mip < _selected_mip_level; ++mip)
            for (auto &extent : _volume_extent) extent = std::max(1u, extent >> 1u);
        for (auto &extent : _volume_extent) extent = std::max(1u, extent);
        if (_captured && _volume_source_pixels != nullptr)
            _volume_extent = {std::max(1u, _volume_source_pixels->_width), std::max(1u, _volume_source_pixels->_height),
                std::max(1u, _volume_source_pixels->_depth)};
        if (!_volume_initialized)
        {
            _volume_view._slice_x = _volume_extent[0] / 2u;
            _volume_view._slice_y = _volume_extent[1] / 2u;
            _volume_view._slice_z = _volume_extent[2] / 2u;
            _volume_orbit.SetTarget(Vector3f::kZero);
            _volume_orbit.SetDistanceLimits(0.5f, 100.0f);
            _volume_orbit.SetCameraPosition(_volume_view._camera_position);
            _volume_initialized = true;
        }
        _volume_view._slice_x = std::min(_volume_view._slice_x, _volume_extent[0] - 1u);
        _volume_view._slice_y = std::min(_volume_view._slice_y, _volume_extent[1] - 1u);
        _volume_view._slice_z = std::min(_volume_view._slice_z, _volume_extent[2] - 1u);
        using Mode = Render::EDebugTextureVolumeMode;
        Vector<String> modes{"X plane", "Y plane", "Z plane"};
        _volume_modes = {Mode::kPlaneX, Mode::kPlaneY, Mode::kPlaneZ};
        const bool float_color = Render::GetDebugTextureSampleKind(desc._format) == Render::EDebugTextureSampleKind::kFloat &&
            !RHI::GetFormatInfo(desc._format)._is_compressed;
        if (!_captured && float_color)
        {
            modes.emplace_back("Orbit slices");
            _volume_modes.emplace_back(Mode::kOrbitSlices);
            if (texture->_volume_alpha_interpretation == Render::EVolumeTextureAlphaInterpretation::kDensity)
            {
                modes.emplace_back("Volume");
                _volume_modes.emplace_back(Mode::kVolume);
            }
        }
        auto found = std::find(_volume_modes.begin(), _volume_modes.end(), _volume_view._mode);
        if (found == _volume_modes.end())
        {
            _volume_view._mode = Mode::kPlaneZ;
            found = std::find(_volume_modes.begin(), _volume_modes.end(), _volume_view._mode);
        }
        _volume_mode_dropdown->SetItems(modes);
        _volume_mode_dropdown->SetSelectedIndex(static_cast<i32>(std::distance(_volume_modes.begin(), found)), false);
        const bool projection = IsVolumeProjection();
        if (_volume_projection_active && !projection)
        {
            _volume_orbit.EndOrbit();
            _volume_orbit_dragging = false;
        }
        _volume_projection_active = projection;
        _preview_widget->SetNavigationEnabled(!projection);
        const bool editable = _active && !_is_frozen;
        _volume_mode_dropdown->SetInteractiveEnabled(editable);
        const auto gain = std::find(kVolumeDensityScales.begin(), kVolumeDensityScales.end(), _volume_view._density_scale);
        _volume_density_dropdown->SetSelectedIndex(gain != kVolumeDensityScales.end()
            ? static_cast<i32>(std::distance(kVolumeDensityScales.begin(), gain)) : 2, false);
        _volume_density_dropdown->SetInteractiveEnabled(editable && !_captured && _volume_view._mode == Mode::kVolume);
        const u32 indices[] = {_volume_view._slice_x, _volume_view._slice_y, _volume_view._slice_z};
        for (u32 axis = 0u; axis < 3u; ++axis)
        {
            _volume_index_inputs[axis]->SetInteractiveEnabled(editable);
            if (!_volume_index_inputs[axis]->IsEditing() && !_volume_index_inputs[axis]->IsDragAdjusting())
                _volume_index_inputs[axis]->SetContent(std::to_string(indices[axis]), false);
        }
        _volume_reset_button->SetInteractiveEnabled(editable && !_captured && float_color);
        const auto meaning = texture->_volume_alpha_interpretation;
        const char *semantics = meaning == Render::EVolumeTextureAlphaInterpretation::kDensity
            ? (_captured || !float_color ? "Producer: density A; raw XYZ planes" : "Producer: density A; Volume available")
            : meaning == Render::EVolumeTextureAlphaInterpretation::kAccumulatedTransmittance ? "Producer: accumulated T; raw slices only"
            : "Producer alpha unspecified; raw slices only";
        _volume_status_text->SetText(std::format("3D {}x{}x{} | X{} Y{} Z{} | {}{} | Camera ({:.3f}, {:.3f}, {:.3f})",
            _volume_extent[0], _volume_extent[1], _volume_extent[2], indices[0], indices[1], indices[2], semantics,
            _captured ? " | Captured XYZ planes; raw A retained" : " | W is not an array layer", _volume_view._camera_position.x,
            _volume_view._camera_position.y, _volume_view._camera_position.z));
    }

    const Render::RDG::RenderGraphTextureSnapshot *RenderGraphTexturePanel::SelectedTexture() const
    {
        if (!_has_selected_resource)
            return nullptr;
        for (const auto &texture : _data_source->Snapshot()._textures)
            if (texture._handle == _selected_resource_handle)
                return &texture;
        return nullptr;
    }

    void RenderGraphTexturePanel::NotifySelection()
    {
        if (!_setting_selection && _selection_callback && _has_selected_resource)
            _selection_callback(_has_selected_access ? _selected_pass_record_index : ~0u,
                _has_selected_access ? _selected_access_index : ~0u, _selected_access_is_output, _selected_resource_handle);
    }

    void RenderGraphTexturePanel::RefreshLogicalLifetime()
    {
        if (_logical_lifetime_text == nullptr) return;
        u32 first = ~0u, last = 0u;
        if (_has_selected_resource)
            for (const auto &pass : _data_source->Snapshot()._passes)
                for (const auto &access : pass._accesses)
                    if (access._handle == _selected_resource_handle)
                    {
                        first = std::min(first, pass._sorted_index);
                        last = std::max(last, pass._sorted_index);
                    }
        _logical_lifetime_text->SetText(first == ~0u
            ? "Logical lifetime unavailable | Physical allocation / aliasing / GPU timestamp unavailable"
            : std::format("Logical lifetime: compiled pass #{} .. #{} | Physical allocation / aliasing / GPU timestamp unavailable", first, last));
    }

    void RenderGraphTexturePanel::AcceptSnapshot(const Render::RDG::RenderGraphDebugSnapshot &snapshot)
    {
        const bool was_setting_selection = _setting_selection;
        _setting_selection = true;
        const auto &previous_snapshot = _data_source->Snapshot();
        const bool rebind_live = !_captured && previous_snapshot._view_id == snapshot._view_id;
        struct AccessBinding
        {
            const Render::RDG::RenderGraphPassSnapshot *_pass = nullptr;
            const Render::RDG::RenderGraphPassAccessSnapshot *_access = nullptr;
        };
        const auto rebind = [this, &previous_snapshot, &snapshot](Render::RDG::RGHandle handle, bool explicit_access) -> AccessBinding
        {
            AccessBinding previous;
            // Resource-only selection uses exactly the last/output boundary preferred by ApplyPreviewRequest, never a display-name match.
            for (auto pass = previous_snapshot._passes.rbegin(); pass != previous_snapshot._passes.rend(); ++pass)
                for (auto access = pass->_accesses.rbegin(); access != pass->_accesses.rend(); ++access)
                {
                    if (!(access->_handle == handle) || (explicit_access && (pass->_record_index != _selected_pass_record_index ||
                        access->_access_index != _selected_access_index || access->_is_output != _selected_access_is_output)))
                        continue;
                    if (previous._access == nullptr || (!explicit_access && access->_is_output && !previous._access->_is_output))
                        previous = {&*pass, &*access};
                }
            if (previous._access == nullptr)
                return {};
            for (const auto &pass : snapshot._passes)
                if (pass._record_index == previous._pass->_record_index)
                    for (const auto &access : pass._accesses)
                        if (access._access_index == previous._access->_access_index && access._is_output == previous._access->_is_output)
                            return {&pass, &access};
            return {};
        };
        bool selected_slot_missing = false;
        if (rebind_live && _has_selected_resource)
        {
            const auto binding = rebind(_selected_resource_handle, _has_selected_access);
            selected_slot_missing = binding._access == nullptr;
            if (!selected_slot_missing)
            {
                _selected_resource_handle = binding._access->_handle;
                _selected_resource_name = binding._access->_resource_name;
                if (_has_selected_access)
                {
                    _selected_pass_name = binding._pass->_name;
                    _selected_pass_ordinal = binding._pass->_name_ordinal;
                }
            }
        }
        if (rebind_live && _has_pinned_resource)
        {
            const auto binding = rebind(_pinned_resource_handle, false);
            _has_pinned_resource = binding._access != nullptr;
            _pinned_resource_handle = binding._access != nullptr ? binding._access->_handle : Render::RDG::RGHandle{};
            _pinned_resource_name = binding._access != nullptr ? binding._access->_resource_name : String{};
        }
        _observed_execution_id = snapshot._execution_id;
        _selected_view_id = snapshot._view_id;
        _thumbnail_execution_id = snapshot._execution_id;
        _data_source->SetSnapshot(snapshot);
        _resource_table->Refresh();
        _access_data_source->SetSnapshot(_data_source->Snapshot(), _has_selected_resource ? _selected_resource_handle : Render::RDG::RGHandle{});
        _access_table->Refresh();
        if (_has_selected_resource && (selected_slot_missing || !_data_source->ContainsHandle(_selected_resource_handle)))
        {
            _has_selected_resource = false;
            _has_selected_access = false;
            _selected_resource_name.clear();
            ClearLocalPreview();
            if (OwnsPreview())
                if (auto *renderer = PreviewRenderer(); renderer != nullptr)
                    renderer->SetDebugTexturePreviewRequest(0u, {});
        }
        // Refresh row highlighting without the user-selection path, which resets mip/slice and would invalidate an in-flight live preview.
        _resource_table->ClearSelection();
        _access_table->ClearSelection();
        if (_has_selected_resource)
        {
            for (i32 row = 0; row < _data_source->GetRowCount(); ++row)
                if (_data_source->GetHandle(row) == _selected_resource_handle)
                {
                    _resource_table->SetSelectedRow(row);
                    break;
                }
            if (_has_selected_access)
                for (i32 row = 0; row < _access_data_source->GetRowCount(); ++row)
                {
                    const auto *access = _access_data_source->GetRow(row);
                    if (access->_record_index == _selected_pass_record_index && access->_access_index == _selected_access_index &&
                        access->_is_output == _selected_access_is_output)
                    {
                        _access_table->SetSelectedRow(row);
                        break;
                    }
                }
        }
        _pin_button->SetText(_has_pinned_resource && _has_selected_resource && _pinned_resource_handle == _selected_resource_handle
            ? "Unpin selected" : "Pin selected");
        UpdateSubresourceControls();
        _setting_selection = was_setting_selection;
    }

    void RenderGraphTexturePanel::SetSnapshot(Ref<const Render::RDG::RenderGraphDebugSnapshot> snapshot, bool captured)
    {
        RefreshOwnership();
        if (_captured == captured && _external_snapshot != nullptr && snapshot != nullptr &&
            _external_snapshot->_frame_index == snapshot->_frame_index && _external_snapshot->_view_id == snapshot->_view_id &&
            _external_snapshot->_execution_id == snapshot->_execution_id && (_is_frozen || _observed_execution_id == snapshot->_execution_id))
        {
            _external_snapshot = std::move(snapshot);
            return;
        }
        const bool changed_source = _captured != captured || (_external_snapshot != nullptr && snapshot != nullptr &&
            (_external_snapshot->_view_id != snapshot->_view_id || (_captured && _external_snapshot->_execution_id != snapshot->_execution_id)));
        const bool preserve_captured_cache = _captured && captured && snapshot != nullptr;
        if (changed_source || snapshot == nullptr)
        {
            if (preserve_captured_cache)
            {
                _preview_widget->SetTexture(nullptr);
                _captured_preview_texture = nullptr;
            }
            else
                ReleasePreview();
            _has_selected_resource = false;
            _has_selected_access = false;
            _has_pinned_resource = false;
            _selected_resource_name.clear();
            _pinned_resource_name.clear();
            _setting_selection = true;
            _resource_table->ClearSelection();
            _access_table->ClearSelection();
            _setting_selection = false;
        }
        _captured = captured;
        _data_source->SetCaptureContext(_captured, _captured_frame);
        _external_snapshot = std::move(snapshot);
        if (_external_snapshot != nullptr)
        {
            _source_dropdown->SetItems({std::format("{} | V{} | G{}", _external_snapshot->_camera_name,
                _external_snapshot->_view_id, _external_snapshot->_execution_id)});
            _source_dropdown->SetSelectedIndex(0, false);
            if (!_is_frozen)
                AcceptSnapshot(*_external_snapshot);
        }
        else
        {
            AcceptSnapshot({});
            _source_dropdown->SetItems({});
            _source_dropdown->SetDisplayText("No graph selected");
        }
        if (captured)
        {
            if (!preserve_captured_cache) ClearLocalPreview();
            _thumbnails_active = false;
            _all_thumbnails_realtime = false;
            _thumbnail_button->SetText("Thumbnails");
            _preview_widget->SetVisible(true);
            _thumbnail_scroll->SetVisible(false);
            _status_text->SetText("Metadata-only capture: historical pixels were not retained");
        }
        UpdateControlState();
        RefreshLogicalLifetime();
    }

    void RenderGraphTexturePanel::SetCapturedImages(Ref<const Render::FrameDebugger::FrameCapture> capture)
    {
        if (_captured_frame == capture) return;
        ClearLocalPreview();
        _captured_frame = std::move(capture);
        _data_source->SetCaptureContext(_captured, _captured_frame);
        _resource_table->Refresh();
        if (_captured_frame != nullptr)
        {
            _selected_display_mode = 0u;
            _selected_exposure_index = 2u;
            _selected_color_space_mode = 0u;
            UpdateSubresourceControls();
        }
        UpdateControlState();
    }

    void RenderGraphTexturePanel::SetPixelCaptureRequestCallback(std::function<void(u32, u32)> callback)
    {
        _pixel_capture_request_callback = std::move(callback);
        ResetPixelPick();
        UpdateControlState();
    }

    void RenderGraphTexturePanel::ResetPixelPick()
    {
        _pixel_pick_source = {};
        _pixel_pick_last_details.clear();
        _pixel_pick_locked = false;
        _pixel_pick_x = _pixel_pick_y = ~0u;
        if (_preview_widget) _preview_widget->InvalidatePaint();
        if (_pixel_pick_text == nullptr) return;
        if (IsVolumeProjection())
        {
            _pixel_pick_text->SetText("Projection has no unique voxel; select an X / Y / Z plane to inspect voxels");
            return;
        }
        _pixel_pick_text->SetText(_captured ? "Hover a retained image to inspect pixels; click to lock/unlock. Drag to pan"
            : _pixel_capture_request_callback ? "Click a pixel to capture its next-frame values. Drag to pan"
            : "Open Graphics Analyzer and capture a frame to inspect pixel values");
    }

    bool RenderGraphTexturePanel::InspectCapturedPixel(const Render::FrameDebugger::CapturedTextureIdentity &identity, u32 x, u32 y)
    {
        if (!_captured || !_active || _captured_frame == nullptr || _external_snapshot == nullptr)
            return true;
        if (_captured_frame->Statistics()._capture_revision != identity._capture_revision ||
            _external_snapshot->_execution_id != identity._graph_execution_id || _selected_pass_record_index != identity._pass_record_index ||
            _selected_access_index != identity._access_index || _selected_access_is_output != identity._is_output ||
            !(_selected_resource_handle == identity._resource_handle) || _selected_mip_level != identity._mip_level ||
            _selected_array_slice != identity._array_slice)
            return true;
        if (IsVolumeTexture() && (_volume_view._mode != _pixel_capture_volume_view._mode ||
            _volume_view._slice_x != _pixel_capture_volume_view._slice_x || _volume_view._slice_y != _pixel_capture_volume_view._slice_y ||
            _volume_view._slice_z != _pixel_capture_volume_view._slice_z))
            return true;
        if (_pixel_pick_source._pixels == nullptr)
            return false;
        OnPixelPick({x, y, x < _pixel_pick_source._pixels->_width && y < _pixel_pick_source._pixels->_height, true});
        return true;
    }

    void RenderGraphTexturePanel::DrawPixelPickOutline(UI::UIRenderer &renderer) const
    {
        if (!_active || !_preview_widget || IsVolumeProjection()) return;
        const auto *texture = _preview_widget->GetTexture();
        if (!texture || _pixel_pick_x >= texture->Width() || _pixel_pick_y >= texture->Height()) return;
        const Vector2f center = _preview_widget->TexturePixelToScreen({static_cast<f32>(_pixel_pick_x) + 0.5f,
            static_cast<f32>(_pixel_pick_y) + 0.5f});
        // Keep the picked texel visible below 8x zoom; at higher zoom the outline follows its exact footprint.
        const f32 side = std::max(8.0f, _preview_widget->GetZoom());
        const Vector2f position = center - Vector2f(side * 0.5f);
        renderer.DrawBox(position, Vector2f(side), 3.0f, Colors::kBlack, 0.9f);
        renderer.DrawBox(position, Vector2f(side), 1.0f, g_editor_style._window_focus_border_color, 0.9f);
    }

    void RenderGraphTexturePanel::OnPixelPick(const TexturePreviewPixelEvent &sample)
    {
        using namespace Render::FrameDebugger;
        if (!_active || _pixel_pick_text == nullptr) return;
        if (IsVolumeProjection())
        {
            _pixel_pick_text->SetText("Projection has no unique voxel; select an X / Y / Z plane to inspect voxels");
            return;
        }
        if (!sample._is_valid)
        {
            if (!_pixel_pick_locked)
            {
                if (_preview_widget && (_pixel_pick_x != ~0u || _pixel_pick_y != ~0u)) _preview_widget->InvalidatePaint();
                _pixel_pick_x = _pixel_pick_y = ~0u;
                const String hint = _captured ? "No texel under pointer; hover the retained image. Drag to pan"
                    : _pixel_capture_request_callback ? "Click a pixel to capture its next-frame values. Drag to pan"
                    : "Open Graphics Analyzer and capture a frame to inspect pixel values";
                _pixel_pick_text->SetSummary(hint, _pixel_pick_last_details.empty() ? hint : "Last sampled pixel | " + _pixel_pick_last_details);
            }
            return;
        }
        if (!_captured)
        {
            if (_pixel_pick_x != sample._x || _pixel_pick_y != sample._y)
            {
                _pixel_pick_x = sample._x;
                _pixel_pick_y = sample._y;
                if (_preview_widget) _preview_widget->InvalidatePaint();
            }
            if (sample._is_click && _has_selected_access && _pixel_capture_request_callback)
            {
                _pixel_capture_volume_view = _volume_view;
                _pixel_capture_request_callback(sample._x, sample._y);
                _pixel_pick_text->SetText("Capturing next-frame pixel values; the retained frame appears when ready");
                return;
            }
            _pixel_pick_text->SetText(std::format("Live display ({}, {}) M{} S{} | {}", sample._x, sample._y,
                _selected_mip_level, _selected_array_slice, _pixel_capture_request_callback
                    ? "Click to capture next-frame values" : "Open Graphics Analyzer to inspect pixel values"));
            return;
        }
        const auto &result = _pixel_pick_source;
        const auto &identity = result._identity;
        if (_captured_frame == nullptr || _external_snapshot == nullptr || result._pixels == nullptr || result._status != ECapturedTextureStatus::kReady ||
            identity._capture_revision != _captured_frame->Statistics()._capture_revision || identity._frame_index != _captured_frame->FrameIndex() ||
            identity._view_id != _external_snapshot->_view_id || identity._graph_execution_id != _external_snapshot->_execution_id ||
            identity._pass_record_index != _selected_pass_record_index || identity._access_index != _selected_access_index ||
            identity._is_output != _selected_access_is_output || !(identity._resource_handle == _selected_resource_handle) ||
            identity._mip_level != _selected_mip_level || identity._array_slice != _selected_array_slice)
            return;
        if (_pixel_pick_locked && !sample._is_click) return;
        const bool same_pixel = _pixel_pick_x == sample._x && _pixel_pick_y == sample._y;
        if (same_pixel && !sample._is_click) return;
        CapturedTexturePixelValue value;
        String error;
        if (!CapturedTextureImage::PickPixel(*result._pixels, sample._x, sample._y, value, error))
        {
            _pixel_pick_text->SetText("Pixel unavailable: " + error);
            return;
        }
        if (sample._is_click) _pixel_pick_locked = !(_pixel_pick_locked && same_pixel);
        _pixel_pick_x = sample._x;
        _pixel_pick_y = sample._y;
        if (_preview_widget) _preview_widget->InvalidatePaint();
        String components;
        for (u32 component = 0u; component < std::min(4u, value._component_count); ++component)
        {
            if (component != 0u) components += ", ";
            if (value._kind == ECapturedTextureValueKind::kUint) components += std::format("{}", value._uint[component]);
            else if (value._kind == ECapturedTextureValueKind::kSint) components += std::format("{}", value._sint[component]);
            else components += std::format("{:.9g}", value._float[component]);
        }
        const char *kind = value._kind == ECapturedTextureValueKind::kUint ? "exact raw uint"
            : value._kind == ECapturedTextureValueKind::kSint ? "exact raw sint" : "decoded linear/normalized";
        const String source_position = result._pixels->_is_plane
            ? std::format("({}, {}, {})", value._source_x, value._source_y, value._source_z)
            : std::format("({}, {})", value._source_x, value._source_y);
        const String details = std::format("{} ({}, {}) = ({}) | {} {} | source {}{} | M{} S{} | "
            "Capture {} Frame {} V{:x} G{} | #{} {} access {} R{} v{}", _pixel_pick_locked ? "Locked" : "Hover", sample._x, sample._y,
            components, RHI::GetFormatInfo(value._source_format)._name, kind, source_position,
            value._is_resampled ? " [thumbnail nearest sample]" : "", identity._mip_level, identity._array_slice,
            identity._capture_revision, identity._frame_index, identity._view_id, identity._graph_execution_id, identity._pass_record_index,
            identity._is_output ? "After" : "Before", identity._access_index, identity._resource_handle._id, identity._resource_handle._version);
        _pixel_pick_last_details = details;
        _pixel_pick_text->SetSummary(result._pixels->_is_plane
            ? std::format("{} XYZ {} = ({})", _pixel_pick_locked ? "Locked" : "Hover", source_position, components)
            : std::format("{} ({}, {}) = ({})", _pixel_pick_locked ? "Locked" : "Hover", sample._x, sample._y, components), details);
    }

    void RenderGraphTexturePanel::SelectResource(Render::RDG::RGHandle handle)
    {
        RefreshOwnership();
        if (_is_frozen)
            return;
        const bool was_setting_selection = _setting_selection;
        _setting_selection = true;
        if (!handle.IsValid() || !_data_source->ContainsHandle(handle))
        {
            _has_selected_resource = false;
            _has_selected_access = false;
            _selected_resource_name.clear();
            _resource_table->ClearSelection();
            _access_table->ClearSelection();
            _access_data_source->SetSnapshot(_data_source->Snapshot());
            _access_table->Refresh();
            _setting_selection = was_setting_selection;
            UpdateSubresourceControls();
            RefreshLogicalLifetime();
            if (!was_setting_selection) ApplyPreviewRequest();
            return;
        }
        const bool changed = !_has_selected_resource || !(_selected_resource_handle == handle);
        _has_selected_resource = true;
        _selected_resource_handle = handle;
        _selected_resource_name = _data_source->ResourceName(handle);
        if (changed)
        {
            _selected_mip_level = 0u;
            _selected_array_slice = 0u;
            _has_selected_access = false;
            _selected_access_is_output = false;
            _access_table->ClearSelection();
        }
        _pin_button->SetText(_has_pinned_resource && _pinned_resource_handle == handle ? "Unpin selected" : "Pin selected");
        _access_data_source->SetSnapshot(_data_source->Snapshot(), handle);
        _access_table->Refresh();
        bool visible_selection = false;
        for (i32 row = 0; row < _data_source->GetRowCount(); ++row)
            if (_data_source->GetHandle(row) == handle)
            {
                _resource_table->SetSelectedRow(row);
                visible_selection = true;
                break;
            }
        if (!visible_selection)
            _resource_table->ClearSelection();
        UpdateSubresourceControls();
        RefreshLogicalLifetime();
        _setting_selection = was_setting_selection;
        if (!was_setting_selection)
            ApplyPreviewRequest();
    }

    void RenderGraphTexturePanel::SelectAccess(u32 pass_record_index, u32 access_index, bool is_output)
    {
        RefreshOwnership();
        if (_is_frozen)
            return;
        const auto &snapshot = _data_source->Snapshot();
        for (const auto &pass : snapshot._passes)
        {
            if (pass._record_index != pass_record_index)
                continue;
            for (const auto &access : pass._accesses)
            {
                if (access._access_index != access_index || access._is_output != is_output)
                    continue;
                const bool was_setting_selection = _setting_selection;
                _setting_selection = true;
                SelectResource(access._handle);
                _selected_resource_name = access._resource_name;
                _has_selected_access = true;
                _selected_pass_record_index = pass._record_index;
                _selected_pass_name = pass._name;
                _selected_pass_ordinal = pass._name_ordinal;
                _selected_access_index = access._access_index;
                _selected_access_is_output = access._is_output;
                for (i32 row = 0; row < _access_data_source->GetRowCount(); ++row)
                {
                    const auto *candidate = _access_data_source->GetRow(row);
                    if (candidate->_record_index == pass_record_index && candidate->_access_index == access_index && candidate->_is_output == is_output)
                    {
                        _access_table->SetSelectedRow(row);
                        break;
                    }
                }
                _setting_selection = was_setting_selection;
                if (!was_setting_selection)
                    ApplyPreviewRequest();
                return;
            }
        }
    }

    void RenderGraphTexturePanel::SelectSubresource(u32 mip_level, u32 array_slice)
    {
        RefreshOwnership();
        if (_is_frozen)
            return;
        _selected_mip_level = mip_level;
        _selected_array_slice = array_slice;
        UpdateSubresourceControls();
        ApplyPreviewRequest();
    }

    bool RenderGraphTexturePanel::AutomationSelectResource(StringView resource_name)
    {
        if (!_captured && !ClaimPreview())
            return false;
        if (_is_frozen)
            AutomationSetFrozen(false);
        if (_standalone)
        {
            auto *renderer = PreviewRenderer();
            if (renderer == nullptr)
                return false;
            const auto snapshots = renderer->GetRenderGraphDebugSnapshots();
            const auto snapshot = std::max_element(snapshots.begin(), snapshots.end(), [](const auto &lhs, const auto &rhs)
                { return lhs._execution_id < rhs._execution_id; });
            if (snapshot == snapshots.end() || snapshot->_execution_id == 0u)
                return false;
            AcceptSnapshot(*snapshot);
        }
        if (_data_source->NameCount(resource_name) != 1u)
            return false;
        for (i32 row = _data_source->GetRowCount() - 1; row >= 0; --row)
        {
            const auto *texture = _data_source->GetTexture(row);
            if (texture == nullptr || texture->_name != resource_name || _data_source->GetCellText(row, 4) != "Previewable")
                continue;
            SelectResource(texture->_handle);
            NotifySelection();
            return _selected_resource_name == resource_name;
        }
        return false;
    }

    void RenderGraphTexturePanel::AutomationSetThumbnailMode(bool all_realtime, bool capture_all)
    {
        if (!ClaimPreview())
            return;
        if (_is_frozen)
            AutomationSetFrozen(false);
        _thumbnails_active = true;
        _all_thumbnails_realtime = all_realtime;
        _thumbnail_scroll->SetVisible(true);
        _preview_widget->SetVisible(false);
        _thumbnail_button->SetText("Hide Thumbnails");
        _all_realtime_button->SetText(all_realtime ? "All Live On" : "All Live");
        UpdateThumbnailRequests(capture_all);
    }

    void RenderGraphTexturePanel::AutomationCancelThumbnailRequests()
    {
        _thumbnails_active = false;
        _all_thumbnails_realtime = false;
        _thumbnail_scroll->SetVisible(false);
        _preview_widget->SetVisible(true);
        _thumbnail_button->SetText("Thumbnails");
        _all_realtime_button->SetText("All Live");
        ClearLocalPreview();
        CancelOwnedThumbnails();
    }

    void RenderGraphTexturePanel::AutomationSetFrozen(bool frozen)
    {
        if (!ClaimPreview())
            return;
        _is_frozen = frozen;
        if (!frozen && !_standalone && _external_snapshot != nullptr && !_captured)
            AcceptSnapshot(*_external_snapshot);
        UpdateControlState();
        if (auto *renderer = PreviewRenderer(); renderer != nullptr)
            renderer->SetDebugTexturePreviewFrozen(frozen);
        if (!frozen)
            ApplyPreviewRequest();
    }

    void RenderGraphTexturePanel::BuildUI()
    {
        const Weak<u8> lifetime = _lifetime;
        auto *layout = _root->AddChild<UI::VerticalBox>();
        layout->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);

        auto *split = layout->AddChild<UI::SplitView>();
        split->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        split->SetRatio(0.42f);
        auto *list_panel = split->AddChild<UI::Border>();
        auto *preview_panel = split->AddChild<UI::Border>();
        list_panel->Thickness(0.0f);
        preview_panel->Thickness(0.0f);
        auto *list_layout = list_panel->AddChild<UI::VerticalBox>();
        list_layout->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *preview_layout = preview_panel->AddChild<UI::VerticalBox>();
        preview_layout->Name("FrameAnalysis.Preview.Pane");
        preview_layout->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);

        _status_text = preview_layout->AddChild<GraphicsAnalyzerSummaryText>();
        _status_text->SetText("Waiting for a RenderGraph execution");
        _status_text->Name("FrameAnalysis.Preview.Status");
        _status_text->SetFontRole(UI::EUIFontRole::kMonospace);
        _status_text->SetSelectable(true);
        _status_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 24.0f});
        auto *lifetime_scroll = preview_layout->AddChild<UI::ScrollView>();
        lifetime_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
        _logical_lifetime_text = lifetime_scroll->AddChild<UI::Text>();
        _logical_lifetime_text->Name("FrameAnalysis.Resources.LogicalLifetime");
        _logical_lifetime_text->SetFontRole(UI::EUIFontRole::kMonospace);
        _logical_lifetime_text->FontSize(11.0f);
        _logical_lifetime_text->SetSelectable(true);
        RefreshLogicalLifetime();

        auto *source_scroll = preview_layout->AddChild<UI::ScrollView>();
        source_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 36.0f});
        auto *source_row = source_scroll->AddChild<UI::HorizontalBox>();
        source_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({_standalone ? 820.0f : 500.0f, 26.0f});
        auto *source_label = source_row->AddChild<UI::Text>("Source");
        source_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({52.0f, 0.0f});
        if (!_standalone) source_label->SetVisibility(UI::EVisibility::kCollapsed);
        _source_dropdown = source_row->AddChild<UI::Dropdown>();
        if (!_standalone) _source_dropdown->SetVisibility(UI::EVisibility::kCollapsed);
        _source_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({260.0f, 0.0f});
        _mip_dropdown = source_row->AddChild<UI::Dropdown>();
        _mip_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({84.0f, 0.0f});
        _slice_dropdown = source_row->AddChild<UI::Dropdown>();
        _slice_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({90.0f, 0.0f});
        _display_mode_dropdown = source_row->AddChild<UI::Dropdown>();
        _display_mode_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({112.0f, 0.0f});
        _exposure_dropdown = source_row->AddChild<UI::Dropdown>(Vector<String>{"-4 EV", "-2 EV", "0 EV", "+2 EV", "+4 EV"});
        _exposure_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({82.0f, 0.0f});
        _color_space_dropdown = source_row->AddChild<UI::Dropdown>(Vector<String>{"Linear", "sRGB"});
        _color_space_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({78.0f, 0.0f});
        _mip_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (lifetime.expired()) return;
            if (index < 0) return;
            if (!_setting_selection) ClaimPreview();
            _selected_mip_level = static_cast<u32>(index);
            ApplyPreviewRequest();
            if (!_setting_selection && _subresource_callback) _subresource_callback(_selected_mip_level, _selected_array_slice);
        };
        _slice_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (lifetime.expired()) return;
            if (index < 0) return;
            if (!_setting_selection) ClaimPreview();
            _selected_array_slice = static_cast<u32>(index);
            ApplyPreviewRequest();
            if (!_setting_selection && _subresource_callback) _subresource_callback(_selected_mip_level, _selected_array_slice);
        };
        _display_mode_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (lifetime.expired()) return;
            if (index < 0) return;
            if (index >= static_cast<i32>(_display_mode_values.size())) return;
            if (!_setting_selection) ClaimPreview();
            _selected_display_mode = _display_mode_values[static_cast<u32>(index)];
            ApplyPreviewRequest();
        };
        _exposure_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (lifetime.expired()) return;
            if (index < 0 || index > 4) return;
            if (!_setting_selection) ClaimPreview();
            _selected_exposure_index = static_cast<u32>(index);
            ApplyPreviewRequest();
        };
        _color_space_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (lifetime.expired()) return;
            if (index < 0 || index > 1) return;
            if (!_setting_selection) ClaimPreview();
            _selected_color_space_mode = static_cast<u32>(index);
            ApplyPreviewRequest();
        };

        auto *debug_scroll = preview_layout->AddChild<UI::ScrollView>();
        debug_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 36.0f});
        auto *debug_row = debug_scroll->AddChild<UI::HorizontalBox>();
        debug_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({550.0f, 26.0f});
        _freeze_button = debug_row->AddChild<UI::Button>("Freeze");
        _freeze_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({72.0f, 0.0f});
        _thumbnail_button = debug_row->AddChild<UI::Button>("Thumbnails");
        _thumbnail_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({100.0f, 0.0f});
        _all_realtime_button = debug_row->AddChild<UI::Button>("All Live");
        _all_realtime_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({76.0f, 0.0f});
        _capture_all_button = debug_row->AddChild<UI::Button>("Capture All");
        _capture_all_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({96.0f, 0.0f});
        _pin_button = debug_row->AddChild<UI::Button>("Pin selected");
        _pin_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({104.0f, 0.0f});

        _volume_controls = preview_layout->AddChild<UI::ScrollView>();
        _volume_controls->Name("FrameAnalysis.Preview.Volume.Controls");
        _volume_controls->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 90.0f});
        auto *volume_layout = _volume_controls->AddChild<UI::VerticalBox>();
        volume_layout->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({540.0f, 78.0f});
        auto *volume_row = volume_layout->AddChild<UI::HorizontalBox>();
        volume_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
        _volume_mode_dropdown = volume_row->AddChild<UI::Dropdown>();
        _volume_mode_dropdown->Name("FrameAnalysis.Preview.Volume.Mode");
        _volume_mode_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({154.0f, 0.0f});
        _volume_mode_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (lifetime.expired() || _setting_selection || _is_frozen || index < 0 || index >= static_cast<i32>(_volume_modes.size())) return;
            if (!_captured && !ClaimPreview()) return;
            _volume_view._mode = _volume_modes[static_cast<u32>(index)];
            InvalidateVolumePlane();
            UpdateVolumeControls();
            ApplyPreviewRequest();
        };
        const char *axis_names[] = {"X", "Y", "Z"};
        for (u32 axis = 0u; axis < 3u; ++axis)
        {
            auto *label = volume_row->AddChild<UI::Text>(axis_names[axis]);
            label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({18.0f, 0.0f});
            auto *input = volume_row->AddChild<UI::InputBlock>("0");
            _volume_index_inputs[axis] = input;
            input->Name(std::format("FrameAnalysis.Preview.Volume.Index{}", axis_names[axis]));
            input->SetIntegerMode();
            input->SetCommitLogEnabled(false);
            input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({48.0f, 0.0f});
            input->_on_content_changed += [this, lifetime, axis](const String &text)
            {
                if (!lifetime.expired()) SetVolumeIndex(axis, text);
            };
            input->_on_submit += [this, lifetime](const String &)
            {
                if (!lifetime.expired()) UpdateVolumeControls();
            };
        }
        _volume_reset_button = volume_row->AddChild<UI::Button>("Reset orbit");
        _volume_reset_button->Name("FrameAnalysis.Preview.Volume.ResetOrbit");
        _volume_reset_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({96.0f, 0.0f});
        _volume_reset_button->OnMouseClick() += [this, lifetime](UI::UIEvent &)
        {
            if (lifetime.expired() || _captured || _is_frozen || !ClaimPreview()) return;
            _volume_view._camera_position = kDefaultVolumeCamera;
            _volume_orbit.SetCameraPosition(_volume_view._camera_position);
            ApplyPreviewRequest();
        };
        auto *density_row = volume_layout->AddChild<UI::HorizontalBox>();
        density_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
        auto *density_label = density_row->AddChild<UI::Text>("Density gain");
        density_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({90.0f, 0.0f});
        _volume_density_dropdown = density_row->AddChild<UI::Dropdown>(Vector<String>{"1x", "10x", "100x", "1000x"});
        _volume_density_dropdown->Name("FrameAnalysis.Preview.Volume.DensityGain");
        _volume_density_dropdown->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({86.0f, 0.0f});
        _volume_density_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (lifetime.expired() || _setting_selection || !_active || _captured || _is_frozen ||
                _volume_view._mode != Render::EDebugTextureVolumeMode::kVolume || index < 0 || index >= 4 || !ClaimPreview()) return;
            _volume_view._density_scale = kVolumeDensityScales[static_cast<u32>(index)];
            ApplyPreviewRequest();
        };
        auto *density_hint = density_row->AddChild<UI::Text>("Debug only; raw voxels unchanged");
        density_hint->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _volume_status_text = volume_layout->AddChild<UI::Text>();
        _volume_status_text->Name("FrameAnalysis.Preview.Volume.Status");
        _volume_status_text->SetFontRole(UI::EUIFontRole::kMonospace);
        _volume_status_text->SetSelectable(true);
        _volume_controls->SetVisibility(UI::EVisibility::kCollapsed);

        auto *search_row = list_layout->AddChild<UI::HorizontalBox>();
        search_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});
        auto *search_label = search_row->AddChild<UI::Text>("Search");
        search_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({52.0f, 0.0f});
        _search_input = search_row->AddChild<UI::InputBlock>(String{});
        _search_input->SetPlaceholder("Resource name");
        _search_input->SetCommitLogEnabled(false);
        _search_input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _search_input->_on_content_changed += [this, lifetime](const String &query)
        {
            if (lifetime.expired()) return;
            if (_setting_selection)
                return;
            if (!_captured)
                ClaimPreview();
            _setting_selection = true;
            _data_source->SetSearch(query);
            _resource_table->Refresh();
            _resource_table->ClearSelection();
            _access_table->ClearSelection();
            _selected_resource_name.clear();
            _has_selected_resource = false;
            _has_selected_access = false;
            _access_data_source->SetSnapshot(_data_source->Snapshot());
            _access_table->Refresh();
            _setting_selection = false;
            ApplyPreviewRequest();
            UpdateThumbnailRequests();
        };

        auto *preview_toolbar = preview_layout->AddChild<UI::HorizontalBox>();
        preview_toolbar->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});
        _fit_button = preview_toolbar->AddChild<UI::Button>("Fit");
        _fit_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({56.0f, 0.0f});
        _one_to_one_button = preview_toolbar->AddChild<UI::Button>("1:1");
        _one_to_one_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({56.0f, 0.0f});
        _pixel_pick_text = preview_layout->AddChild<GraphicsAnalyzerSummaryText>();
        _pixel_pick_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
        _pixel_pick_text->Name("FrameAnalysis.Preview.PixelPick");
        _pixel_pick_text->SetFontRole(UI::EUIFontRole::kMonospace);
        _pixel_pick_text->SetSelectable(true);
        ResetPixelPick();
        _preview_widget = preview_layout->AddChild<TexturePreviewWidget>();
        _preview_widget->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _preview_widget->SetShowCheckerboard(false);
        _preview_widget->SetShowPixelGrid(false);
        _preview_widget->SetOverlayCallback([this, lifetime](UI::UIRenderer &renderer, const Vector4f &)
        {
            if (!lifetime.expired()) DrawPixelPickOutline(renderer);
        });
        _preview_widget->SetPixelPickCallback([this, lifetime](const TexturePreviewPixelEvent &sample)
        {
            if (!lifetime.expired()) OnPixelPick(sample);
        });
        _preview_widget->OnMouseDown() += [this, lifetime](UI::UIEvent &event)
        {
            if (lifetime.expired() || !_active || _captured || _is_frozen || !IsVolumeProjection() || !OwnsPreview() ||
                event._key_code != EKey::kLBUTTON) return;
            _volume_orbit.SetCameraPosition(_volume_view._camera_position);
            _volume_orbit.BeginOrbit(event._mouse_position - _preview_widget->GetContentRect().xy);
            _volume_orbit_dragging = true;
            event._is_handled = true;
        };
        _preview_widget->OnMouseMove() += [this, lifetime](UI::UIEvent &event)
        {
            if (lifetime.expired() || !_active || _captured || _is_frozen || !_volume_orbit_dragging || !IsVolumeProjection() || !OwnsPreview()) return;
            _volume_orbit.Orbit(event._mouse_position - _preview_widget->GetContentRect().xy);
            _volume_view._camera_position = _volume_orbit.GetCameraPosition();
            ApplyPreviewRequest();
            event._is_handled = true;
        };
        _preview_widget->OnMouseUp() += [this, lifetime](UI::UIEvent &event)
        {
            if (lifetime.expired() || event._key_code != EKey::kLBUTTON || !_volume_orbit_dragging) return;
            _volume_orbit.EndOrbit();
            _volume_orbit_dragging = false;
            event._is_handled = true;
        };
        _preview_widget->OnMouseScroll() += [this, lifetime](UI::UIEvent &event)
        {
            if (lifetime.expired() || !_active || _captured || _is_frozen || !IsVolumeProjection() || !OwnsPreview()) return;
            _volume_orbit.Zoom(event._scroll_delta);
            _volume_view._camera_position = _volume_orbit.GetCameraPosition();
            ApplyPreviewRequest();
            event._is_handled = true;
        };
        _thumbnail_scroll = preview_layout->AddChild<UI::ScrollView>();
        _thumbnail_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _thumbnail_content = _thumbnail_scroll->AddChild<UI::VerticalBox>();
        _thumbnail_content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _thumbnail_scroll->SetVisible(false);
        _fit_button->OnMouseClick() += [this, lifetime](UI::UIEvent &)
        {
            if (!lifetime.expired()) _preview_widget->Fit();
        };
        _one_to_one_button->OnMouseClick() += [this, lifetime](UI::UIEvent &)
        {
            if (!lifetime.expired()) _preview_widget->SetZoom(1.0f);
        };
        _freeze_button->OnMouseClick() += [this, lifetime](UI::UIEvent &)
        {
            if (!lifetime.expired()) AutomationSetFrozen(!_is_frozen);
        };
        _thumbnail_button->OnMouseClick() += [this, lifetime](UI::UIEvent &)
        {
            if (lifetime.expired()) return;
            if (!ClaimPreview()) return;
            _thumbnails_active = !_thumbnails_active;
            _thumbnail_button->SetText(_thumbnails_active ? "Hide Thumbnails" : "Thumbnails");
            _thumbnail_scroll->SetVisible(_thumbnails_active);
            _preview_widget->SetVisible(!_thumbnails_active);
            if (!_thumbnails_active)
            {
                CancelOwnedThumbnails();
                _thumbnail_images.clear();
                _thumbnail_labels.clear();
                _thumbnail_texture_refs.clear();
                _thumbnail_content->ClearChildren();
            }
            else
                UpdateThumbnailRequests();
        };
        _all_realtime_button->OnMouseClick() += [this, lifetime](UI::UIEvent &)
        {
            if (lifetime.expired()) return;
            if (!ClaimPreview()) return;
            _all_thumbnails_realtime = !_all_thumbnails_realtime;
            _all_realtime_button->SetText(_all_thumbnails_realtime ? "All Live On" : "All Live");
            _thumbnails_active = true;
            _thumbnail_scroll->SetVisible(true);
            _preview_widget->SetVisible(false);
            _thumbnail_button->SetText("Hide Thumbnails");
            UpdateThumbnailRequests();
        };
        _capture_all_button->OnMouseClick() += [this, lifetime](UI::UIEvent &)
        {
            if (lifetime.expired()) return;
            if (!ClaimPreview()) return;
            _thumbnails_active = true;
            _thumbnail_scroll->SetVisible(true);
            _preview_widget->SetVisible(false);
            _thumbnail_button->SetText("Hide Thumbnails");
            _capture_all_pending = true;
            UpdateThumbnailRequests(true);
            _capture_all_pending = false;
        };
        _pin_button->OnMouseClick() += [this, lifetime](UI::UIEvent &)
        {
            if (lifetime.expired()) return;
            if (!_has_selected_resource || !ClaimPreview())
                return;
            _has_pinned_resource = !_has_pinned_resource || !(_pinned_resource_handle == _selected_resource_handle);
            _pinned_resource_handle = _selected_resource_handle;
            _pinned_resource_name = _has_pinned_resource ? _selected_resource_name : String{};
            _pin_button->SetText(_has_pinned_resource ? "Unpin selected" : "Pin selected");
            UpdateThumbnailRequests();
        };
        auto *list_access_split = list_layout->AddChild<UI::SplitView>();
        list_access_split->_is_horizontal = false;
        list_access_split->SetRatio(0.62f);
        list_access_split->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *resource_panel = list_access_split->AddChild<UI::VerticalBox>();
        auto *resource_label = resource_panel->AddChild<UI::Text>("Resources / Versions");
        resource_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 20.0f});
        _resource_table = resource_panel->AddChild<UI::UITableElement>();
        _resource_table->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        const auto add_column = [this](String name, f32 width, bool stretch = false)
        {
            UI::TableColumn column;
            column._name = std::move(name);
            column._width = width;
            column._stretch = stretch;
            column._sortable = true;
            _resource_table->AddColumn(column);
        };
        add_column("Resource", 250.0f);
        add_column("Storage", 90.0f);
        add_column("Extent", 130.0f);
        add_column("Format", 110.0f);
        add_column("Status", 120.0f);
        _resource_table->SetDataSource(_data_source.get());

        auto *access_panel = list_access_split->AddChild<UI::VerticalBox>();
        auto *access_label = access_panel->AddChild<UI::Text>("Pass Access Sequence");
        access_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 20.0f});
        _access_table = access_panel->AddChild<UI::UITableElement>();
        _access_table->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        const auto add_access_column = [this](String name, f32 width, bool stretch = false)
        {
            UI::TableColumn column;
            column._name = std::move(name);
            column._width = width;
            column._stretch = stretch;
            column._sortable = false;
            _access_table->AddColumn(column);
        };
        add_access_column("Pass", 150.0f);
        add_access_column("Boundary", 72.0f);
        add_access_column("Usage", 108.0f);
        add_access_column("Version", 56.0f);
        add_access_column("Subresource", 150.0f);
        add_access_column("Content", 120.0f);
        _access_table->SetDataSource(_access_data_source.get());

        _resource_table->_on_selection_changed += [this, lifetime](i32 row)
        {
            if (lifetime.expired()) return;
            if (_setting_selection)
                return;
            if (!_captured)
                ClaimPreview();
            const auto handle = _data_source->GetHandle(row);
            if (!handle.IsValid())
            {
                _has_selected_resource = false;
                _has_selected_access = false;
                _selected_resource_name.clear();
                ApplyPreviewRequest();
                return;
            }
            SelectResource(handle);
            NotifySelection();
        };
        _access_table->_on_selection_changed += [this, lifetime](i32 row_index)
        {
            if (lifetime.expired()) return;
            if (_setting_selection)
                return;
            if (!_captured)
                ClaimPreview();
            const auto *row = _access_data_source->GetRow(row_index);
            if (row == nullptr)
            {
                _has_selected_access = false;
                ApplyPreviewRequest();
                return;
            }
            SelectAccess(row->_record_index, row->_access_index, row->_is_output);
            NotifySelection();
        };
        _source_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (lifetime.expired()) return;
            if (!_standalone || _captured || index < 0 || index >= static_cast<i32>(_source_view_ids.size()))
                return;
            ClaimPreview();
            _selected_view_id = _source_view_ids[static_cast<u32>(index)];
            _observed_execution_id = 0u;
            _has_pinned_resource = false;
            _has_selected_resource = false;
            _has_selected_access = false;
            _pinned_resource_name.clear();
            _selected_resource_name.clear();
            _pin_button->SetText("Pin selected");
            _setting_selection = true;
            _resource_table->ClearSelection();
            _access_table->ClearSelection();
            _setting_selection = false;
            ClearLocalPreview();
            ResetOwnedRequests();
        };
        _resource_table->Name("FrameAnalysis.Resources.Table");
        _access_table->Name("FrameAnalysis.Resources.Accesses");
        _search_input->Name("FrameAnalysis.Resources.Search");
        _source_dropdown->Name("FrameAnalysis.Preview.Source");
        _mip_dropdown->Name("FrameAnalysis.Preview.Mip");
        _slice_dropdown->Name("FrameAnalysis.Preview.Slice");
        _display_mode_dropdown->Name("FrameAnalysis.Preview.DisplayMode");
        _exposure_dropdown->Name("FrameAnalysis.Preview.Exposure");
        _color_space_dropdown->Name("FrameAnalysis.Preview.ColorSpace");
        _freeze_button->Name("FrameAnalysis.Preview.Freeze");
        _thumbnail_button->Name("FrameAnalysis.Preview.Thumbnails");
        _all_realtime_button->Name("FrameAnalysis.Preview.AllLive");
        _capture_all_button->Name("FrameAnalysis.Preview.CaptureAll");
        _pin_button->Name("FrameAnalysis.Preview.Pin");
        _fit_button->Name("FrameAnalysis.Preview.Fit");
        _one_to_one_button->Name("FrameAnalysis.Preview.OneToOne");
        _preview_widget->Name("FrameAnalysis.Preview.Image");
    }

    void RenderGraphTexturePanel::UpdateSubresourceControls()
    {
        Vector<String> mip_items;
        Vector<String> slice_items;
        if (const auto *texture = [&]() -> const Render::RDG::RenderGraphTextureSnapshot *
            {
                for (const auto &candidate: _data_source->Snapshot()._textures)
                    if (_has_selected_resource && candidate._handle == _selected_resource_handle) return &candidate;
                return nullptr;
            }(); texture != nullptr && texture->_has_physical_desc)
        {
            const auto &desc = texture->_physical_desc;
            for (u32 mip = 0u; mip < desc._mip_levels; ++mip) mip_items.emplace_back(std::format("Mip {}", mip));
            const u32 layer_count = desc._dimension == RHI::ETextureDimension::k3D ? 0u : desc._array_layers;
            if (desc._dimension == RHI::ETextureDimension::k3D) slice_items.emplace_back("3D mip");
            for (u32 slice = 0u; slice < layer_count; ++slice)
                slice_items.emplace_back(desc._cube_compatible
                    ? std::format("Cube {} Face {}", slice / 6u, slice % 6u) : std::format("Slice {}", slice));
        }
        if (mip_items.empty()) mip_items.emplace_back("Mip —");
        if (slice_items.empty()) slice_items.emplace_back("Slice —");
        _selected_mip_level = std::min<u32>(_selected_mip_level, static_cast<u32>(mip_items.size() - 1u));
        _selected_array_slice = std::min<u32>(_selected_array_slice, static_cast<u32>(slice_items.size() - 1u));
        _mip_dropdown->SetItems(mip_items);
        _slice_dropdown->SetItems(slice_items);
        _mip_dropdown->SetSelectedIndex(static_cast<i32>(_selected_mip_level), false);
        _slice_dropdown->SetSelectedIndex(static_cast<i32>(_selected_array_slice), false);
        const auto *selected_texture = [&]() -> const Render::RDG::RenderGraphTextureSnapshot *
        {
            for (const auto &candidate: _data_source->Snapshot()._textures)
                if (_has_selected_resource && candidate._handle == _selected_resource_handle) return &candidate;
            return nullptr;
        }();
        const bool is_depth = !_captured && selected_texture != nullptr && selected_texture->_has_physical_desc &&
            RHI::HasAnyFlags(RHI::GetFormatInfo(selected_texture->_physical_desc._format)._aspects,
                             RHI::EFormatAspect::kDepth);
        Vector<String> display_items;
        _display_mode_values.clear();
        if (is_depth)
        {
            display_items.emplace_back("Depth Raw");
            _display_mode_values.emplace_back(5u);
            if (_data_source->Snapshot()._depth_linearization_available)
            {
                display_items.emplace_back("Depth Linear");
                _display_mode_values.emplace_back(6u);
            }
            else if (_selected_display_mode == 6u)
                _selected_display_mode = 5u;
            if (_selected_display_mode < 5u) _selected_display_mode = 5u;
        }
        else
        {
            display_items = {"RGBA", "Red", "Green", "Blue", "Alpha"};
            _display_mode_values = {0u, 1u, 2u, 3u, 4u};
            if (_selected_display_mode > 4u) _selected_display_mode = 0u;
        }
        _display_mode_dropdown->SetItems(display_items);
        const auto selected_mode = std::find(_display_mode_values.begin(), _display_mode_values.end(), _selected_display_mode);
        const i32 selected_mode_index = selected_mode != _display_mode_values.end()
            ? static_cast<i32>(std::distance(_display_mode_values.begin(), selected_mode)) : 0;
        _display_mode_dropdown->SetSelectedIndex(selected_mode_index, false);
        _exposure_dropdown->SetSelectedIndex(static_cast<i32>(_selected_exposure_index), false);
        _color_space_dropdown->SetSelectedIndex(static_cast<i32>(_selected_color_space_mode), false);
        UpdateControlState();
    }

    void RenderGraphTexturePanel::ApplyPreviewRequest()
    {
        if (_captured)
        {
            if (_active) UpdateCapturedPreview();
            return;
        }
        if (!_active || _captured || _is_frozen || !OwnsPreview())
            return;
        auto *renderer = PreviewRenderer();
        if (renderer == nullptr)
            return;
        if (!_has_selected_resource || _selected_resource_name.empty())
        {
            renderer->SetDebugTexturePreviewRequest(0u, {});
            _preview_widget->SetTexture(nullptr);
            _preview_texture = nullptr;
            return;
        }
        const auto *texture = SelectedTexture();
        if (texture == nullptr)
        {
            renderer->SetDebugTexturePreviewRequest(0u, {});
            _preview_widget->SetTexture(nullptr);
            _preview_texture = nullptr;
            _status_text->SetText("Buffer / unavailable texture metadata: pixel preview is unavailable");
            return;
        }
        const auto &snapshot = _data_source->Snapshot();
        const Render::RDG::RenderGraphPassSnapshot *selected_pass = nullptr;
        const Render::RDG::RenderGraphPassAccessSnapshot *selected_access = nullptr;
        for (auto pass = snapshot._passes.rbegin(); pass != snapshot._passes.rend(); ++pass)
            for (auto access = pass->_accesses.rbegin(); access != pass->_accesses.rend(); ++access)
            {
                if (!(access->_handle == _selected_resource_handle))
                    continue;
                if (_has_selected_access && (pass->_record_index != _selected_pass_record_index ||
                    access->_access_index != _selected_access_index || access->_is_output != _selected_access_is_output))
                    continue;
                if (selected_access == nullptr || (!_has_selected_access && access->_is_output && !selected_access->_is_output))
                {
                    selected_pass = &*pass;
                    selected_access = &*access;
                }
            }
        if (selected_access == nullptr || selected_pass == nullptr ||
            (!_has_selected_access && _data_source->NameCount(_selected_resource_name) > 1u))
        {
            renderer->SetDebugTexturePreviewRequest(0u, {});
            ClearLocalPreview();
            _status_text->SetText(_data_source->NameCount(_selected_resource_name) > 1u
                ? "Preview unavailable: duplicate display names require an explicit pass access boundary"
                : "Preview unavailable: no matching resource-version access boundary");
            return;
        }
        renderer->SetDebugTexturePreviewRequest(_selected_view_id, _selected_resource_name, selected_pass->_record_index,
            selected_pass->_name, selected_pass->_name_ordinal, selected_access->_access_index, selected_access->_is_output,
            _selected_mip_level, _selected_array_slice, _selected_display_mode, _selected_exposure_index, _selected_color_space_mode);
        if (IsVolumeTexture())
        {
            UpdateVolumeControls();
            const auto rect = _preview_widget->GetContentRect();
            _volume_view._view_width = static_cast<u32>(std::max(1.0f, std::floor(rect.z)));
            _volume_view._view_height = static_cast<u32>(std::max(1.0f, std::floor(rect.w)));
            renderer->SetDebugTextureVolumeView(_volume_view);
        }
    }

    void RenderGraphTexturePanel::UpdateThumbnailRequests(bool capture_all)
    {
        if (!_active || _captured || !OwnsPreview())
            return;
        auto *renderer = PreviewRenderer();
        if (renderer == nullptr || _selected_view_id == 0u || !_thumbnails_active)
            return;
        const auto &snapshot = _data_source->Snapshot();
        Vector<const Render::RDG::RenderGraphTextureSnapshot *> candidates;
        if (_all_thumbnails_realtime || capture_all)
        {
            for (const auto &texture : snapshot._textures)
                candidates.emplace_back(&texture);
        }
        else
        {
            i32 first_row = 0, last_row = _data_source->GetRowCount();
            _resource_table->GetVisibleRowRange(first_row, last_row);
            for (i32 row = first_row; row < last_row; ++row)
                if (const auto *texture = _data_source->GetTexture(row); texture != nullptr)
                    candidates.emplace_back(texture);
        }
        if (_has_pinned_resource)
            for (const auto &texture : snapshot._textures)
                if (texture._handle == _pinned_resource_handle)
                    candidates.insert(candidates.begin(), &texture);
        std::stable_sort(candidates.begin(), candidates.end(), [this](const auto *lhs, const auto *rhs)
        {
            const bool lhs_pinned = _has_pinned_resource && lhs->_handle == _pinned_resource_handle;
            const bool rhs_pinned = _has_pinned_resource && rhs->_handle == _pinned_resource_handle;
            if (lhs_pinned != rhs_pinned) return lhs_pinned;
            return lhs->_handle._version > rhs->_handle._version;
        });
        Vector<Render::DebugTexturePreviewSelection> selections;
        for (const auto *texture : candidates)
        {
            if (texture == nullptr || !texture->_is_allocated || !texture->_has_physical_desc ||
                _data_source->NameCount(texture->_name) != 1u ||
                std::any_of(selections.begin(), selections.end(), [texture](const auto &selection) { return selection._resource_name == texture->_name; }))
                continue;
            const auto &desc = texture->_physical_desc;
            if (desc._dimension != RHI::ETextureDimension::k2D || desc._sample_count != 1u ||
                !RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kSampled))
                continue;
            const bool is_depth = RHI::HasAnyFlags(RHI::GetFormatInfo(desc._format)._aspects, RHI::EFormatAspect::kDepth);
            const bool supported_depth = desc._format == RHI::EPixelFormat::kD16Unorm || desc._format == RHI::EPixelFormat::kD24UnormS8Uint ||
                desc._format == RHI::EPixelFormat::kD32Float || desc._format == RHI::EPixelFormat::kD32FloatS8Uint;
            const bool supported_color = Render::IsDebugTextureColorFormatSupported(desc._format);
            if (!supported_color && !(is_depth && supported_depth))
                continue;
            const Render::RDG::RenderGraphPassAccessSnapshot *last_access = nullptr;
            const Render::RDG::RenderGraphPassSnapshot *last_pass = nullptr;
            for (auto pass = snapshot._passes.rbegin(); pass != snapshot._passes.rend(); ++pass)
                for (auto access = pass->_accesses.rbegin(); access != pass->_accesses.rend(); ++access)
                    if (access->_handle == texture->_handle && (last_access == nullptr || (access->_is_output && !last_access->_is_output)))
                    {
                        last_access = &*access;
                        last_pass = &*pass;
                    }
            if (last_access == nullptr || last_pass == nullptr ||
                (last_access->_is_output && last_access->_access._store == Render::ELoadStoreAction::kNotCare))
                continue;
            selections.push_back({texture->_name, last_pass->_record_index, last_pass->_name, last_access->_access_index, last_access->_is_output});
        }
        renderer->SetDebugTextureThumbnailRequests(_selected_view_id, std::move(selections), capture_all, _all_thumbnails_realtime);
    }

    void RenderGraphTexturePanel::UpdateThumbnailImages()
    {
        if (!_active || _captured || !OwnsPreview())
            return;
        auto *renderer = PreviewRenderer();
        if (renderer == nullptr)
            return;
        const auto results = renderer->GetDebugTextureThumbnailResults();
        bool rebuild = results.size() != _thumbnail_images.size();
        if (!rebuild)
        {
            for (const auto &result: results)
                if (!_thumbnail_images.contains(result._resource_name))
                {
                    rebuild = true;
                    break;
                }
        }
        if (rebuild)
        {
            _thumbnail_images.clear();
            _thumbnail_labels.clear();
            _thumbnail_content->ClearChildren();
            for (const auto &result: results)
            {
                auto *card = _thumbnail_content->AddChild<UI::HorizontalBox>();
                card->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                    .Size({0.0f, 72.0f});
                auto *image = card->AddChild<UI::Image>();
                image->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                    .Size({108.0f, 0.0f});
                auto *label = card->AddChild<UI::Text>(std::format("{}  |  Frame {}", result._resource_name,
                                                                   result._source_frame));
                label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
                _thumbnail_images.emplace(result._resource_name, image);
                _thumbnail_labels.emplace(result._resource_name, label);
            }
        }
        _thumbnail_texture_refs.clear();
        _thumbnail_texture_refs.reserve(results.size());
        u64 preview_bytes = 0u;
        u32 stale_count = 0u;
        for (const auto &result: results)
        {
            _thumbnail_texture_refs.push_back(result._texture);
            if (result._texture != nullptr)
            {
                const auto desc = result._texture->GetPhysicalTextureDesc();
                preview_bytes += static_cast<u64>(desc._extent._width) * desc._extent._height *
                    RHI::GetFormatInfo(desc._format)._bytes_per_block;
            }
            stale_count += result._source_frame < _data_source->FrameIndex() ? 1u : 0u;
            const auto image = _thumbnail_images.find(result._resource_name);
            if (image != _thumbnail_images.end())
                image->second->SetTexture(result._texture.get());
            const auto label = _thumbnail_labels.find(result._resource_name);
            if (label != _thumbnail_labels.end())
                label->second->SetText(std::format("{}  |  Frame {}{}", result._resource_name,
                    result._source_frame, result._source_frame < _data_source->FrameIndex() ? "  |  stale" : ""));
        }
        if (_thumbnails_active)
        {
            const String capture_status = renderer->GetDebugTextureThumbnailStatus();
            if (!capture_status.empty())
            {
                if (capture_status.starts_with("Captured "))
                    _status_text->SetText(std::format("Captured {} previews from {} declared texture versions in one frame  |  {:.1f} KiB previews",
                        results.size(), _data_source->Snapshot()._textures.size(), static_cast<f32>(preview_bytes) / 1024.0f));
                else
                    _status_text->SetText(std::format("{}  |  {} previews / {} stale / {:.1f} KiB  |  {}",
                        capture_status, results.size(), stale_count, static_cast<f32>(preview_bytes) / 1024.0f,
                        _all_thumbnails_realtime ? "All realtime" : "Visible thumbnails, 4 frame cadence"));
            }
        }
    }

    void RenderGraphTexturePanel::UpdateCapturedPreview()
    {
        using namespace Render::FrameDebugger;
        const auto unavailable = [this](String message)
        {
            _preview_widget->SetTexture(nullptr);
            _captured_preview_texture = nullptr;
            ResetPixelPick();
            _pixel_pick_text->SetText("Pixel pick unavailable: " + message);
            _status_text->SetText(std::move(message));
            UpdateControlState();
        };
        if (_captured_frame == nullptr || _captured_frame->Options()._output_mode == EFrameCaptureOutputMode::kMetadataOnly)
            return unavailable(_external_snapshot != nullptr ? "Metadata-only capture: historical pixels were not retained"
                : "Metadata-only capture: select a graph execution to browse resources");
        if (_external_snapshot == nullptr)
            return unavailable("Captured pixels: select the source graph execution");
        if (!_has_selected_resource || !_has_selected_access)
            return unavailable("Captured pixels: select an explicit texture Before / After access");
        if (_volume_source_pixels != nullptr &&
            (_volume_source_identity._graph_execution_id != _external_snapshot->_execution_id ||
                !(_volume_source_identity._resource_handle == _selected_resource_handle) ||
                _volume_source_identity._pass_record_index != _selected_pass_record_index ||
                _volume_source_identity._access_index != _selected_access_index || _volume_source_identity._is_output != _selected_access_is_output ||
                _volume_source_identity._mip_level != _selected_mip_level || _volume_source_identity._array_slice != _selected_array_slice))
        {
            InvalidateVolumePlane();
            _volume_source_pixels = nullptr;
        }
        CapturedTextureResult selected;
        CapturedTextureResult access_failure;
        u32 access_results = 0u;
        bool found = false;
        for (const auto &slot : _captured_frame->CapturedImages())
        {
            const auto result = slot->Snapshot();
            const auto &identity = result._identity;
            if (identity._capture_revision != _captured_frame->Statistics()._capture_revision ||
                identity._frame_index != _captured_frame->FrameIndex() || identity._view_id != _external_snapshot->_view_id ||
                identity._pass_record_index != _selected_pass_record_index || identity._access_index != _selected_access_index ||
                identity._is_output != _selected_access_is_output || identity._graph_execution_id != _external_snapshot->_execution_id ||
                !(identity._resource_handle == _selected_resource_handle))
                continue;
            ++access_results;
            access_failure = result;
            if (identity._mip_level == _selected_mip_level && identity._array_slice == _selected_array_slice)
            {
                selected = result;
                found = true;
                break;
            }
        }
        if (!found && _captured_frame->Options()._output_mode == EFrameCaptureOutputMode::kFullFrame && access_results == 1u &&
            access_failure._status != ECapturedTextureStatus::kReady && access_failure._status != ECapturedTextureStatus::kPending)
            return unavailable(std::format("{} | Entire access unavailable: {}", CapturedTextureImage::StatusName(access_failure._status),
                access_failure._message));
        if (!found)
            return unavailable(std::format("Not retained | Capture {} Frame {} V{:x} G{} | #{} {} access {} | R{} v{} M{} S{}",
                _captured_frame->Statistics()._capture_revision, _captured_frame->FrameIndex(), _external_snapshot->_view_id,
                _external_snapshot->_execution_id, _selected_pass_record_index, _selected_access_is_output ? "After" : "Before",
                _selected_access_index, _selected_resource_handle._id, _selected_resource_handle._version, _selected_mip_level, _selected_array_slice));
        const auto &identity = selected._identity;
        const String source = std::format("Capture {} Frame {} V{:x} G{} | #{} {} access {} | R{} v{} M{} S{}",
            identity._capture_revision, identity._frame_index, identity._view_id, identity._graph_execution_id, identity._pass_record_index,
            identity._is_output ? "After" : "Before", identity._access_index, identity._resource_handle._id,
            identity._resource_handle._version, identity._mip_level, identity._array_slice);
        if (selected._status != ECapturedTextureStatus::kReady || selected._pixels == nullptr)
            return unavailable(std::format("{} | {}{}{}", CapturedTextureImage::StatusName(selected._status), source,
                selected._message.empty() ? "" : " | ", selected._message));
        if (selected._pixels->_is_volume)
        {
            if (_volume_source_pixels != selected._pixels)
            {
                InvalidateVolumePlane();
                _volume_source_pixels = selected._pixels;
                _volume_source_identity = selected._identity;
            }
            UpdateVolumeControls();
            const auto axis = _volume_view._mode == Render::EDebugTextureVolumeMode::kPlaneX ? ECapturedTexturePlaneAxis::kX
                : _volume_view._mode == Render::EDebugTextureVolumeMode::kPlaneY ? ECapturedTexturePlaneAxis::kY : ECapturedTexturePlaneAxis::kZ;
            const u32 index = axis == ECapturedTexturePlaneAxis::kX ? _volume_view._slice_x
                : axis == ECapturedTexturePlaneAxis::kY ? _volume_view._slice_y : _volume_view._slice_z;
            if (_volume_plane_pixels == nullptr || _volume_plane_pixels->_plane_axis != axis || _volume_plane_pixels->_plane_index != index)
            {
                // Drop the old plane before extracting another: only the complete captured mip and one CPU plane are retained by this panel.
                InvalidateVolumePlane();
                String error;
                if (!CapturedTextureImage::ExtractPlane(*_volume_source_pixels, axis, index, _volume_plane_pixels, error))
                    return unavailable("Captured volume plane unavailable: " + error + " | " + source);
            }
            selected._pixels = _volume_plane_pixels;
        }
        else if (_volume_source_pixels != nullptr)
        {
            InvalidateVolumePlane();
            _volume_source_pixels = nullptr;
        }
        const auto &pixels = *selected._pixels;
        if (pixels._width == 0u || pixels._height == 0u || pixels._width >= 16384u || pixels._height >= 16384u ||
            pixels._rgba.size() != static_cast<u64>(pixels._width) * pixels._height * 4u)
            return unavailable("Captured image payload is invalid for preview upload | " + source);
        const u32 display_mode = _selected_display_mode <= 4u ? _selected_display_mode : 0u;
        if (_captured_cache_display_mode != display_mode)
        {
            _preview_widget->SetTexture(nullptr);
            _captured_preview_texture = nullptr;
            _captured_texture_cache.clear();
            _captured_upload_failures.clear();
            _captured_gpu_payload_bytes = 0u;
            _captured_cache_display_mode = display_mode;
        }
        if (const auto failed = _captured_upload_failures.find(selected._pixels.get()); failed != _captured_upload_failures.end())
            return unavailable(failed->second + " | " + source);
        auto uploaded = _captured_texture_cache.find(selected._pixels.get());
        if (uploaded == _captured_texture_cache.end())
        {
            const u64 bytes = static_cast<u64>(pixels._rgba.size()) * sizeof(f32);
            const u64 budget = _captured_frame->Options()._gpu_preview_budget;
            if (_captured_frame->Options()._output_mode == EFrameCaptureOutputMode::kFullFrame && bytes <= budget &&
                (_captured_gpu_payload_bytes > budget || bytes > budget - _captured_gpu_payload_bytes))
            {
                // Full-frame CPU history outlives a bounded, on-demand GPU display cache. Native submissions retain old uploads through their fences.
                _preview_widget->SetTexture(nullptr);
                _captured_preview_texture = nullptr;
                _captured_texture_cache.clear();
                _captured_gpu_payload_bytes = 0u;
            }
            if (_captured_gpu_payload_bytes > budget || bytes > budget - _captured_gpu_payload_bytes)
                return unavailable("GPU preview payload budget exceeded; CPU historical pixels remain retained | " + source);
            try
            {
                Render::TextureDesc desc;
                desc._width = static_cast<u16>(pixels._width);
                desc._height = static_cast<u16>(pixels._height);
                desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
                desc._mip_num = 1u;
                desc._is_linear = true;
                desc._is_readable = false;
                auto texture = Render::Texture2D::Create(desc);
                if (texture == nullptr)
                    throw std::runtime_error("Texture2D allocation returned no preview target");
                // The legacy setter copies its input into this texture's private upload backing; captured pixels stay immutable.
                texture->SetPixelData(reinterpret_cast<u8 *>(const_cast<f32 *>(pixels._rgba.data())), 0u);
                if (display_mode != 0u)
                {
                    auto *rgba = static_cast<f32 *>(texture->GetPixelData(0u));
                    for (u64 pixel = 0u; pixel < static_cast<u64>(pixels._width) * pixels._height; ++pixel)
                    {
                        const f32 channel = rgba[pixel * 4u + display_mode - 1u];
                        rgba[pixel * 4u] = rgba[pixel * 4u + 1u] = rgba[pixel * 4u + 2u] = channel;
                        rgba[pixel * 4u + 3u] = 1.0f;
                    }
                }
                else if (pixels._is_plane)
                {
                    auto *rgba = static_cast<f32 *>(texture->GetPixelData(0u));
                    for (u64 pixel = 0u; pixel < static_cast<u64>(pixels._width) * pixels._height; ++pixel) rgba[pixel * 4u + 3u] = 1.0f;
                }
                texture->Apply();
                uploaded = _captured_texture_cache.emplace(selected._pixels.get(), std::move(texture)).first;
                _captured_gpu_payload_bytes += bytes;
            }
            catch (const std::exception &error)
            {
                const String failure = "Captured preview upload failed: " + String(error.what());
                _captured_upload_failures.emplace(selected._pixels.get(), failure);
                return unavailable(failure + " | " + source);
            }
        }
        _captured_preview_texture = uploaded->second;
        const bool upload_ready = _captured_preview_texture->IsReady();
        _preview_widget->SetTexture(upload_ready ? _captured_preview_texture.get() : nullptr);
        if (_pixel_pick_source._pixels != selected._pixels ||
            _pixel_pick_source._identity._capture_revision != selected._identity._capture_revision ||
            _pixel_pick_source._identity._frame_index != selected._identity._frame_index ||
            _pixel_pick_source._identity._view_id != selected._identity._view_id ||
            _pixel_pick_source._identity._graph_execution_id != selected._identity._graph_execution_id ||
            _pixel_pick_source._identity._pass_record_index != selected._identity._pass_record_index ||
            _pixel_pick_source._identity._access_index != selected._identity._access_index ||
            _pixel_pick_source._identity._is_output != selected._identity._is_output ||
            !(_pixel_pick_source._identity._resource_handle == selected._identity._resource_handle) ||
            _pixel_pick_source._identity._mip_level != selected._identity._mip_level ||
            _pixel_pick_source._identity._array_slice != selected._identity._array_slice)
            ResetPixelPick();
        _pixel_pick_source = selected;
        const bool explain_mapping = Render::GetDebugTextureSampleKind(pixels._format) != Render::EDebugTextureSampleKind::kFloat ||
            RHI::GetFormatInfo(pixels._format)._is_compressed;
        const String volume_plane = pixels._is_plane ? std::format(" | 3D {} plane {} opaque; raw A retained",
            pixels._plane_axis == ECapturedTexturePlaneAxis::kX ? "X" : pixels._plane_axis == ECapturedTexturePlaneAxis::kY ? "Y" : "Z",
            pixels._plane_index) : String{};
        const String details = std::format("{} | {} | {}x{} linear RGBA32F | Preview payload {:.1f}/{:.1f} MiB{}{}{}",
            upload_ready ? "Captured" : "Captured pixels ready; preview upload pending", source, pixels._width, pixels._height,
            static_cast<f32>(_captured_gpu_payload_bytes) / (1024.0f * 1024.0f),
            static_cast<f32>(_captured_frame->Options()._gpu_preview_budget) / (1024.0f * 1024.0f),
            explain_mapping ? " | " : "", explain_mapping ? Render::DebugTextureDisplayMappingLabel(pixels._format) : "", volume_plane);
        _status_text->SetSummary(std::format("{} | {}x{} | {} | M{} S{}", upload_ready ? "Captured" : "Uploading preview",
            pixels._width, pixels._height, RHI::GetFormatInfo(pixels._format)._name, identity._mip_level, identity._array_slice), details);
        UpdateControlState();
    }

    void RenderGraphTexturePanel::Update(f32 dt)
    {
        (void) dt;
        if (!_active)
            return;
        RefreshOwnership();
        const bool owns_preview = OwnsPreview();
        if (_captured)
        {
            if (_data_source->RefreshCaptureStatus()) _resource_table->Refresh();
            UpdateCapturedPreview();
            return;
        }
        auto *renderer = PreviewRenderer();
        if (renderer == nullptr)
        {
            ClearLocalPreview();
            _status_text->SetText("RenderPipeline renderer is unavailable");
            return;
        }
        if (owns_preview && _is_frozen != renderer->IsDebugTexturePreviewFrozen())
        {
            _is_frozen = renderer->IsDebugTexturePreviewFrozen();
            UpdateControlState();
        }
        if (_standalone)
        {
            auto snapshots = renderer->GetRenderGraphDebugSnapshots();
            std::sort(snapshots.begin(), snapshots.end(), [](const auto &lhs, const auto &rhs) { return lhs._view_id < rhs._view_id; });
            _source_view_ids.clear();
            _source_labels.clear();
            for (const auto &source : snapshots)
            {
                _source_view_ids.emplace_back(source._view_id);
                _source_labels.emplace_back(std::format("{} (V{:016x})", source._camera_name, source._view_id));
            }
            _source_dropdown->SetItems(_source_labels);
            if (snapshots.empty())
            {
                _source_dropdown->SetDisplayText("No RenderGraph source");
                AcceptSnapshot({});
                _has_selected_resource = false;
                _has_selected_access = false;
                _selected_resource_name.clear();
                ClearLocalPreview();
                if (owns_preview)
                {
                    renderer->SetDebugTexturePreviewRequest(0u, {});
                    renderer->SetDebugTextureThumbnailRequests(0u, {});
                    renderer->SetDebugTexturePreviewFrozen(false);
                    _is_frozen = false;
                    UpdateControlState();
                }
                _status_text->SetText("Waiting for a RenderGraph execution");
                return;
            }
            auto selected = std::find_if(snapshots.begin(), snapshots.end(), [this](const auto &source) { return source._view_id == _selected_view_id; });
            if (selected == snapshots.end())
            {
                selected = std::max_element(snapshots.begin(), snapshots.end(), [](const auto &lhs, const auto &rhs)
                    { return lhs._execution_id < rhs._execution_id; });
                _has_selected_resource = false;
                _has_selected_access = false;
                _has_pinned_resource = false;
                _selected_resource_name.clear();
                ClearLocalPreview();
            }
            _source_dropdown->SetSelectedIndex(static_cast<i32>(std::distance(snapshots.begin(), selected)), false);
            if (!_is_frozen && selected->_execution_id != _observed_execution_id)
                AcceptSnapshot(*selected);
            else if (_is_frozen && selected->_execution_id != _observed_execution_id && owns_preview)
            {
                const auto thumbnails = renderer->GetDebugTextureThumbnailResults();
                if (!thumbnails.empty() && thumbnails.front()._source_frame == selected->_frame_index)
                    AcceptSnapshot(*selected);
            }
        }
        else if (_external_snapshot == nullptr)
        {
            _status_text->SetText("Select a graph execution to browse resources");
            return;
        }
        if (!owns_preview)
        {
            ClearLocalPreview();
            _is_frozen = false;
            UpdateControlState();
            _status_text->SetText(_preview_state == nullptr ? "Live preview owner is unavailable"
                : "Live preview is not owned here; focus this panel or select a resource to claim it");
            return;
        }
        if (!_is_frozen)
        {
            ApplyPreviewRequest();
            if (_thumbnails_active)
                UpdateThumbnailRequests(_capture_all_pending);
            _capture_all_pending = false;
        }
        UpdateThumbnailImages();
        _preview_texture = renderer->GetDebugTexturePreview();
        _preview_widget->SetTexture(_preview_texture.get());
        const auto &snapshot = _data_source->Snapshot();
        if (_thumbnails_active)
        {
            if (_has_selected_resource && _data_source->NameCount(_selected_resource_name) > 1u)
                _status_text->SetText("Thumbnails unavailable for duplicate names; select an explicit access for single preview");
            return;
        }
        if (_preview_texture == nullptr)
        {
            if (snapshot._execution_status != "Executed")
                _status_text->SetText(snapshot._execution_status);
            else if (_has_selected_resource && SelectedTexture() == nullptr)
                _status_text->SetText("Buffer metadata only; texture pixel preview is unavailable");
            else if (!_has_selected_resource)
                _status_text->SetText(_data_source->GetRowCount() == 0 ? "RenderGraph executed without declared resources"
                    : "Select a texture or pass access boundary");
            else if (!_has_selected_access && _data_source->NameCount(_selected_resource_name) > 1u)
                _status_text->SetText("Preview unavailable: duplicate names require an explicit pass access boundary");
            else
            {
                const auto *texture = SelectedTexture();
                const auto &desc = texture->_physical_desc;
                const auto &format = RHI::GetFormatInfo(desc._format);
                String reason;
                const bool is_depth = RHI::HasAnyFlags(format._aspects, RHI::EFormatAspect::kDepth);
                const bool supported_depth = desc._format == RHI::EPixelFormat::kD16Unorm || desc._format == RHI::EPixelFormat::kD24UnormS8Uint ||
                    desc._format == RHI::EPixelFormat::kD32Float || desc._format == RHI::EPixelFormat::kD32FloatS8Uint;
                if (!texture->_has_physical_desc) reason = "Physical description unavailable";
                else if (desc._dimension != RHI::ETextureDimension::k2D && desc._dimension != RHI::ETextureDimension::k3D)
                    reason = "Unsupported dimension: Live preview requires a 2D / 3D texture";
                else if (desc._sample_count != 1u) reason = "Unsupported MSAA: Live preview requires a single-sample texture";
                else if ((!is_depth && !Render::IsDebugTextureColorFormatSupported(desc._format)) || (is_depth && !supported_depth))
                    reason = std::format("Unsupported format {}: no supported sampled-color/depth preview path", format._name);
                else if (!RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kSampled)) reason = "Source usage does not permit a sampled SRV";
                else if (_selected_mip_level >= desc._mip_levels || _selected_array_slice >= desc._array_layers)
                    reason = "Selected mip/slice is outside the physical texture";
                else if (desc._extent._width == 0u || desc._extent._height == 0u ||
                    desc._extent._width > 0xFFFFu || desc._extent._height > 0xFFFFu)
                    reason = "Source extent is outside the Live preview texture limit";
                else
                {
                    u32 width = desc._extent._width, height = desc._extent._height;
                    for (u32 mip = 0u; mip < _selected_mip_level; ++mip)
                    {
                        width = std::max(1u, width >> 1u);
                        height = std::max(1u, height >> 1u);
                    }
                    if (IsVolumeTexture())
                    {
                        if (IsVolumeProjection()) { width = _volume_view._view_width; height = _volume_view._view_height; }
                        else if (_volume_view._mode == Render::EDebugTextureVolumeMode::kPlaneX)
                            { width = _volume_extent[1]; height = _volume_extent[2]; }
                        else if (_volume_view._mode == Render::EDebugTextureVolumeMode::kPlaneY) height = _volume_extent[2];
                    }
                    const u64 bytes = static_cast<u64>(width) * height * 4u * sizeof(f32);
                    if (bytes > Render::kDebugTexturePreviewBudgetBytes)
                        reason = std::format("{}x{} RGBA32F preview needs {:.1f} MiB; limit {:.0f} MiB. Select a higher mip",
                            width, height, static_cast<f64>(bytes) / (1024.0 * 1024.0),
                            static_cast<f64>(Render::kDebugTexturePreviewBudgetBytes) / (1024.0 * 1024.0));
                }
                if (IsVolumeTexture())
                {
                    const auto backend_status = renderer->GetDebugTexturePreviewStatus();
                    if (!backend_status.empty()) reason = backend_status;
                }
                if (reason.empty()) reason = "Selected access has no ready preview; inspect its content state and backend SRV capability";
                _status_text->SetText(std::format("Live preview unavailable | {} [{} v{}] M{} S{} | {}", _selected_resource_name,
                    _selected_resource_handle._id, _selected_resource_handle._version, _selected_mip_level, _selected_array_slice, reason));
            }
        }
        else
        {
            const auto *texture = SelectedTexture();
            const bool is_depth = texture != nullptr && texture->_has_physical_desc &&
                RHI::HasAnyFlags(RHI::GetFormatInfo(texture->_physical_desc._format)._aspects, RHI::EFormatAspect::kDepth);
            const bool explain_mapping = texture != nullptr && texture->_has_physical_desc &&
                (Render::GetDebugTextureSampleKind(texture->_physical_desc._format) != Render::EDebugTextureSampleKind::kFloat ||
                    RHI::GetFormatInfo(texture->_physical_desc._format)._is_compressed);
            const String volume_status = IsVolumeTexture() ? " | " + renderer->GetDebugTexturePreviewStatus() : String{};
            const u64 preview_frame = IsVolumeTexture() ? renderer->GetDebugTexturePreviewSourceFrame() : _data_source->FrameIndex();
            const String details = std::format("{} | Frame {} | {} | {} versions | mip {} slice {}{}{}{}{} | "
                "Live selection V{:x} G{} | #{} {} access {} | R{} v{}", _is_frozen ? "Frozen" : "Live",
                preview_frame, _data_source->CameraName(), _data_source->GetRowCount(), _selected_mip_level, _selected_array_slice,
                is_depth && !snapshot._depth_linearization_available ? " | Linear depth unavailable: camera near/far missing" : "",
                explain_mapping ? " | " : "", explain_mapping ? Render::DebugTextureDisplayMappingLabel(texture->_physical_desc._format) : "", volume_status,
                snapshot._view_id, snapshot._execution_id, _selected_pass_record_index, _selected_access_is_output ? "After" : "Before",
                _selected_access_index, _selected_resource_handle._id, _selected_resource_handle._version);
            _status_text->SetSummary(std::format("{} | {}x{} | {} | M{} S{}", _is_frozen ? "Frozen" : "Live",
                _preview_texture->Width(), _preview_texture->Height(),
                texture != nullptr && texture->_has_physical_desc ? RHI::GetFormatInfo(texture->_physical_desc._format)._name : "Texture",
                _selected_mip_level, _selected_array_slice), details);
        }
    }
}
