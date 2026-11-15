#include "Widgets/RenderGraphTextureWindow.h"
#include "Editors/TexturePreviewWidget.h"

#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Dock/DockManager.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Element/UITableElement.h"
#include "UI/UISlot.h"

#include <format>
#include <cctype>
#include <algorithm>

namespace Ailu::Editor
{
    class RenderGraphTextureWindow::ResourceTableDataSource final : public UI::TableDataSource
    {
    public:
        void SetSnapshot(Render::RDG::RenderGraphDebugSnapshot snapshot)
        {
            _frame_index = snapshot._frame_index;
            _camera_runtime_id = snapshot._camera_runtime_id;
            _camera_name = snapshot._camera_name;
            std::stable_sort(snapshot._textures.begin(), snapshot._textures.end(), [](const auto &lhs, const auto &rhs)
            {
                if (lhs._name != rhs._name)
                    return lhs._name < rhs._name;
                if (lhs._is_imported != rhs._is_imported)
                    return lhs._is_imported < rhs._is_imported;
                if (lhs._physical_desc._format != rhs._physical_desc._format)
                    return lhs._physical_desc._format < rhs._physical_desc._format;
                if (lhs._physical_desc._extent._width != rhs._physical_desc._extent._width)
                    return lhs._physical_desc._extent._width < rhs._physical_desc._extent._width;
                return lhs._physical_desc._extent._height < rhs._physical_desc._extent._height;
            });
            _snapshot = std::move(snapshot);
            RebuildVisibleRows();
        }

        void SetSearch(String query)
        {
            _search = std::move(query);
            RebuildVisibleRows();
        }

        u64 FrameIndex() const { return _frame_index; }
        u64 CameraRuntimeId() const { return _camera_runtime_id; }
        const String &CameraName() const { return _camera_name; }
        const Render::RDG::RenderGraphDebugSnapshot &Snapshot() const { return _snapshot; }

        i32 GetRowCount() const override
        {
            return static_cast<i32>(_visible_rows.size());
        }

        const Render::RDG::RenderGraphTextureSnapshot *GetTexture(i32 row) const
        {
            return row >= 0 && row < static_cast<i32>(_visible_rows.size())
                ? &_snapshot._textures[_visible_rows[static_cast<u32>(row)]] : nullptr;
        }

        String GetCellText(i32 row, i32 column) const override
        {
            const auto *texture_ptr = GetTexture(row);
            if (texture_ptr == nullptr)
                return {};
            const auto &texture = *texture_ptr;
            const auto &desc = texture._physical_desc;
            switch (column)
            {
            case 0: return texture._name;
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
                if (!texture._is_allocated) return "Not allocated";
                if (NameCount(texture._name) > 1u) return "Ambiguous name";
                if (desc._dimension != RHI::ETextureDimension::k2D) return "Unsupported dimension";
                if (desc._sample_count != 1u) return "Unsupported MSAA";
                const bool is_depth = RHI::HasAnyFlags(RHI::GetFormatInfo(desc._format)._aspects, RHI::EFormatAspect::kDepth);
                const bool depth_supported = desc._format == RHI::EPixelFormat::kD16Unorm ||
                    desc._format == RHI::EPixelFormat::kD24UnormS8Uint || desc._format == RHI::EPixelFormat::kD32Float ||
                    desc._format == RHI::EPixelFormat::kD32FloatS8Uint;
                if (is_depth && !depth_supported) return "Unsupported depth format";
                if (!is_depth && desc._format != RHI::EPixelFormat::kRGBA8Unorm &&
                    desc._format != RHI::EPixelFormat::kRGBA8UnormSrgb && desc._format != RHI::EPixelFormat::kRGBA16Float)
                    return "Unsupported format";
                if (!RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kSampled)) return "Not sampleable";
                return "Previewable";
            }
            default: return {};
            }
        }

    private:
        u32 NameCount(StringView name) const
        {
            u32 count = 0u;
            for (const auto &texture: _snapshot._textures)
                if (texture._name == name && texture._name != "RenderGraphTextureDebuggerPreview")
                    ++count;
            return count;
        }

        void RebuildVisibleRows()
        {
            _visible_rows.clear();
            String folded_search = _search;
            std::transform(folded_search.begin(), folded_search.end(), folded_search.begin(),
                           [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
            for (u32 i = 0u; i < _snapshot._textures.size(); ++i)
            {
                const auto &texture = _snapshot._textures[i];
                if (texture._name == "RenderGraphTextureDebuggerPreview")
                    continue;
                String folded_name = texture._name;
                std::transform(folded_name.begin(), folded_name.end(), folded_name.begin(),
                               [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
                if (folded_name.find(folded_search) != String::npos)
                    _visible_rows.emplace_back(i);
            }
        }

        Render::RDG::RenderGraphDebugSnapshot _snapshot;
        Vector<u32> _visible_rows;
        String _search;
        String _camera_name;
        u64 _frame_index = 0u;
        u64 _camera_runtime_id = 0u;
    };

    class RenderGraphTextureWindow::PassAccessTableDataSource final : public UI::TableDataSource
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

        void SetSnapshot(const Render::RDG::RenderGraphDebugSnapshot &snapshot, StringView resource_name)
        {
            _rows.clear();
            for (const auto &pass: snapshot._passes)
            {
                for (const auto &access: pass._accesses)
                {
                    if (!resource_name.empty() && access._resource_name != resource_name)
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

    RenderGraphTextureWindow::RenderGraphTextureWindow() : DockWindow("Render Graph Textures", {820.0f, 520.0f})
    {
        _data_source = MakeScope<ResourceTableDataSource>();
        _access_data_source = MakeScope<PassAccessTableDataSource>();
        BuildUI();
    }

    RenderGraphTextureWindow::~RenderGraphTextureWindow()
    {
        if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
        {
            renderer->SetDebugTexturePreviewFrozen(false);
            renderer->SetDebugTexturePreviewRequest(0u, {});
        }
        if (_preview_widget != nullptr)
            _preview_widget->SetTexture(nullptr);
        _preview_texture = nullptr;
    }

    bool RenderGraphTextureWindow::AutomationSelectResource(StringView resource_name)
    {
        if (_is_frozen)
            AutomationSetFrozen(false);
        auto *renderer = Render::RenderPipeline::Get().GetRenderer();
        if (renderer == nullptr)
            return false;
        auto snapshots = renderer->GetRenderGraphDebugSnapshots();
        const auto snapshot = std::max_element(snapshots.begin(), snapshots.end(), [](const auto &lhs, const auto &rhs)
        {
            return lhs._execution_id < rhs._execution_id;
        });
        if (snapshot == snapshots.end() || snapshot->_execution_id == 0u)
            return false;
        _selected_camera_runtime_id = snapshot->_camera_runtime_id;
        _observed_execution_id = snapshot->_execution_id;
        _data_source->SetSnapshot(*snapshot);
        UpdateSubresourceControls();
        _resource_table->Refresh();
        _access_data_source->SetSnapshot(_data_source->Snapshot(), resource_name);
        _access_table->Refresh();
        for (i32 row = 0; row < _data_source->GetRowCount(); ++row)
        {
            const auto *texture = _data_source->GetTexture(row);
            if (texture == nullptr || texture->_name != resource_name || _data_source->GetCellText(row, 4) != "Previewable")
                continue;
            _resource_table->SetSelectedRow(row);
            return _selected_resource_name == resource_name;
        }
        return false;
    }

    void RenderGraphTextureWindow::AutomationSetThumbnailMode(bool all_realtime, bool capture_all)
    {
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

    void RenderGraphTextureWindow::AutomationCancelThumbnailRequests()
    {
        _capture_all_pending = false;
        _thumbnails_active = false;
        _all_thumbnails_realtime = false;
        _thumbnail_scroll->SetVisible(false);
        _preview_widget->SetVisible(true);
        _thumbnail_button->SetText("Thumbnails");
        _all_realtime_button->SetText("All Live");
        _thumbnail_images.clear();
        _thumbnail_labels.clear();
        _thumbnail_texture_refs.clear();
        _thumbnail_content->ClearChildren();
        if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
            renderer->SetDebugTextureThumbnailRequests(0u, {});
    }

    void RenderGraphTextureWindow::AutomationSetFrozen(bool frozen)
    {
        _is_frozen = frozen;
        _freeze_button->SetText(frozen ? "Live" : "Freeze");
        _search_input->SetInteractiveEnabled(!frozen);
        _source_dropdown->SetInteractiveEnabled(!frozen);
        _mip_dropdown->SetInteractiveEnabled(!frozen);
        _slice_dropdown->SetInteractiveEnabled(!frozen);
        _display_mode_dropdown->SetInteractiveEnabled(!frozen);
        _exposure_dropdown->SetInteractiveEnabled(!frozen);
        _color_space_dropdown->SetInteractiveEnabled(!frozen);
        _thumbnail_button->SetInteractiveEnabled(!frozen);
        _all_realtime_button->SetInteractiveEnabled(!frozen);
        _capture_all_button->SetInteractiveEnabled(!frozen);
        _pin_button->SetInteractiveEnabled(!frozen);
        _resource_table->SetInteractiveEnabled(!frozen);
        _access_table->SetInteractiveEnabled(!frozen);
        if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
            renderer->SetDebugTexturePreviewFrozen(frozen);
    }

    void RenderGraphTextureWindow::BuildUI()
    {
        auto *layout = _content_root->AddChild<UI::VerticalBox>();
        layout->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);

        _status_text = layout->AddChild<UI::Text>("Waiting for a RenderGraph execution");
        _status_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 24.0f});

        auto *source_row = layout->AddChild<UI::HorizontalBox>();
        source_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});
        auto *source_label = source_row->AddChild<UI::Text>("Source");
        source_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({52.0f, 0.0f});
        _source_dropdown = source_row->AddChild<UI::Dropdown>();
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
        _mip_dropdown->_on_selected_changed += [this](i32 index)
        {
            if (index < 0) return;
            _selected_mip_level = static_cast<u32>(index);
            ApplyPreviewRequest();
        };
        _slice_dropdown->_on_selected_changed += [this](i32 index)
        {
            if (index < 0) return;
            _selected_array_slice = static_cast<u32>(index);
            ApplyPreviewRequest();
        };
        _display_mode_dropdown->_on_selected_changed += [this](i32 index)
        {
            if (index < 0) return;
            if (index >= static_cast<i32>(_display_mode_values.size())) return;
            _selected_display_mode = _display_mode_values[static_cast<u32>(index)];
            ApplyPreviewRequest();
        };
        _exposure_dropdown->_on_selected_changed += [this](i32 index)
        {
            if (index < 0 || index > 4) return;
            _selected_exposure_index = static_cast<u32>(index);
            ApplyPreviewRequest();
        };
        _color_space_dropdown->_on_selected_changed += [this](i32 index)
        {
            if (index < 0 || index > 1) return;
            _selected_color_space_mode = static_cast<u32>(index);
            ApplyPreviewRequest();
        };

        auto *debug_row = layout->AddChild<UI::HorizontalBox>();
        debug_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});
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

        auto *search_row = layout->AddChild<UI::HorizontalBox>();
        search_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});
        auto *search_label = search_row->AddChild<UI::Text>("Search");
        search_label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({52.0f, 0.0f});
        _search_input = search_row->AddChild<UI::InputBlock>();
        _search_input->SetPlaceholder("Texture name");
        _search_input->SetCommitLogEnabled(false);
        _search_input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _search_input->_on_content_changed += [this](const String &query)
        {
            _data_source->SetSearch(query);
            _resource_table->Refresh();
            _resource_table->ClearSelection();
            _access_table->ClearSelection();
            _selected_resource_name.clear();
            _has_selected_access = false;
            _selected_camera_runtime_id = 0u;
            _access_data_source->SetSnapshot(_data_source->Snapshot(), {});
            _access_table->Refresh();
            if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
                renderer->SetDebugTexturePreviewRequest(0u, {});
        };

        auto *split = layout->AddChild<UI::SplitView>();
        split->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        split->SetRatio(0.42f);

        auto *list_panel = split->AddChild<UI::Border>();
        auto *preview_panel = split->AddChild<UI::Border>();
        list_panel->Thickness(0.0f);
        preview_panel->Thickness(0.0f);
        auto *preview_layout = preview_panel->AddChild<UI::VerticalBox>();
        preview_layout->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *preview_toolbar = preview_layout->AddChild<UI::HorizontalBox>();
        preview_toolbar->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
            .Size({0.0f, 28.0f});
        _fit_button = preview_toolbar->AddChild<UI::Button>("Fit");
        _fit_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({56.0f, 0.0f});
        _one_to_one_button = preview_toolbar->AddChild<UI::Button>("1:1");
        _one_to_one_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
            .Size({56.0f, 0.0f});
        _preview_widget = preview_layout->AddChild<TexturePreviewWidget>();
        _preview_widget->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _preview_widget->SetShowCheckerboard(false);
        _preview_widget->SetShowPixelGrid(false);
        _thumbnail_scroll = preview_layout->AddChild<UI::ScrollView>();
        _thumbnail_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _thumbnail_content = _thumbnail_scroll->AddChild<UI::VerticalBox>();
        _thumbnail_content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _thumbnail_scroll->SetVisible(false);
        _fit_button->OnMouseClick() += [this](UI::UIEvent &) { _preview_widget->Fit(); };
        _one_to_one_button->OnMouseClick() += [this](UI::UIEvent &) { _preview_widget->SetZoom(1.0f); };
        _freeze_button->OnMouseClick() += [this](UI::UIEvent &)
        {
            _is_frozen = !_is_frozen;
            _freeze_button->SetText(_is_frozen ? "Live" : "Freeze");
            _search_input->SetInteractiveEnabled(!_is_frozen);
            _source_dropdown->SetInteractiveEnabled(!_is_frozen);
            _mip_dropdown->SetInteractiveEnabled(!_is_frozen);
            _slice_dropdown->SetInteractiveEnabled(!_is_frozen);
            _display_mode_dropdown->SetInteractiveEnabled(!_is_frozen);
            _exposure_dropdown->SetInteractiveEnabled(!_is_frozen);
            _color_space_dropdown->SetInteractiveEnabled(!_is_frozen);
            _thumbnail_button->SetInteractiveEnabled(!_is_frozen);
            _all_realtime_button->SetInteractiveEnabled(!_is_frozen);
            _capture_all_button->SetInteractiveEnabled(!_is_frozen);
            _pin_button->SetInteractiveEnabled(!_is_frozen);
            _resource_table->SetInteractiveEnabled(!_is_frozen);
            _access_table->SetInteractiveEnabled(!_is_frozen);
            if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
                renderer->SetDebugTexturePreviewFrozen(_is_frozen);
        };
        _thumbnail_button->OnMouseClick() += [this](UI::UIEvent &)
        {
            _thumbnails_active = !_thumbnails_active;
            _thumbnail_button->SetText(_thumbnails_active ? "Hide Thumbnails" : "Thumbnails");
            _thumbnail_scroll->SetVisible(_thumbnails_active);
            _preview_widget->SetVisible(!_thumbnails_active);
            if (!_thumbnails_active)
            {
                if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
                    renderer->SetDebugTextureThumbnailRequests(0u, {});
                _thumbnail_images.clear();
                _thumbnail_labels.clear();
                _thumbnail_texture_refs.clear();
                _thumbnail_content->ClearChildren();
            }
            else
                UpdateThumbnailRequests();
        };
        _all_realtime_button->OnMouseClick() += [this](UI::UIEvent &)
        {
            _all_thumbnails_realtime = !_all_thumbnails_realtime;
            _all_realtime_button->SetText(_all_thumbnails_realtime ? "All Live On" : "All Live");
            _thumbnails_active = true;
            _thumbnail_scroll->SetVisible(true);
            _preview_widget->SetVisible(false);
            _thumbnail_button->SetText("Hide Thumbnails");
            UpdateThumbnailRequests();
        };
        _capture_all_button->OnMouseClick() += [this](UI::UIEvent &)
        {
            _thumbnails_active = true;
            _thumbnail_scroll->SetVisible(true);
            _preview_widget->SetVisible(false);
            _thumbnail_button->SetText("Hide Thumbnails");
            _capture_all_pending = true;
            UpdateThumbnailRequests(true);
            _capture_all_pending = false;
        };
        _pin_button->OnMouseClick() += [this](UI::UIEvent &)
        {
            if (_selected_resource_name.empty())
                return;
            if (_pinned_resource_name == _selected_resource_name)
                _pinned_resource_name.clear();
            else
                _pinned_resource_name = _selected_resource_name;
            _pin_button->SetText(_pinned_resource_name.empty() ? "Pin selected" : "Unpin selected");
            UpdateThumbnailRequests();
        };
        auto *list_access_split = list_panel->AddChild<UI::SplitView>();
        list_access_split->_is_horizontal = false;
        list_access_split->SetRatio(0.62f);
        list_access_split->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *resource_panel = list_access_split->AddChild<UI::VerticalBox>();
        auto *resource_label = resource_panel->AddChild<UI::Text>("Textures");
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
        add_column("Texture", 250.0f, true);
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
        add_access_column("Pass", 150.0f, true);
        add_access_column("Boundary", 72.0f);
        add_access_column("Usage", 108.0f);
        add_access_column("Version", 56.0f);
        add_access_column("Subresource", 150.0f, true);
        add_access_column("Content", 120.0f);
        _access_table->SetDataSource(_access_data_source.get());

        _content_widget->SetUpdateMode(UI::EWidgetUpdateMode::kEveryFrame);
        _content_widget->SetTextureCacheMode(UI::EWidgetTextureCacheMode::kGeometry);
        _resource_table->_on_selection_changed += [this](i32 row)
        {
            const auto *texture = _data_source->GetTexture(row);
            auto *renderer = Render::RenderPipeline::Get().GetRenderer();
            if (renderer == nullptr || texture == nullptr)
            {
                _selected_camera_runtime_id = 0u;
                _selected_resource_name.clear();
                _has_selected_access = false;
                _access_data_source->SetSnapshot(_data_source->Snapshot(), {});
                _access_table->Refresh();
                if (renderer != nullptr)
                    renderer->SetDebugTexturePreviewRequest(0u, {});
                return;
            }
            _selected_camera_runtime_id = _data_source->CameraRuntimeId();
            _selected_resource_name = texture->_name;
            _pin_button->SetText(_pinned_resource_name == _selected_resource_name ? "Unpin selected" : "Pin selected");
            _selected_mip_level = 0u;
            _selected_array_slice = 0u;
            UpdateSubresourceControls();
            _has_selected_access = false;
            _access_table->ClearSelection();
            _access_data_source->SetSnapshot(_data_source->Snapshot(), _selected_resource_name);
            _access_table->Refresh();
            ApplyPreviewRequest();
        };
        _access_table->_on_selection_changed += [this](i32 row_index)
        {
            const auto *row = _access_data_source->GetRow(row_index);
            auto *renderer = Render::RenderPipeline::Get().GetRenderer();
            if (row == nullptr || renderer == nullptr)
            {
                _has_selected_access = false;
                if (renderer != nullptr)
                    renderer->SetDebugTexturePreviewRequest(_selected_camera_runtime_id, _selected_resource_name);
                return;
            }
            _has_selected_access = true;
            _selected_pass_record_index = row->_record_index;
            _selected_pass_name = row->_pass_name;
            _selected_pass_ordinal = row->_pass_ordinal;
            _selected_access_index = row->_access_index;
            _selected_access_is_output = row->_is_output;
            ApplyPreviewRequest();
        };
        _source_dropdown->_on_selected_changed += [this](i32 index)
        {
            if (index < 0 || index >= static_cast<i32>(_source_camera_ids.size()))
                return;
            _selected_camera_runtime_id = _source_camera_ids[static_cast<u32>(index)];
            _observed_execution_id = 0u;
            _pinned_resource_name.clear();
            _pin_button->SetText("Pin selected");
            _selected_resource_name.clear();
            _has_selected_access = false;
            _capture_all_pending = false;
            _resource_table->ClearSelection();
            _access_table->ClearSelection();
            if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
            {
                renderer->SetDebugTexturePreviewRequest(0u, {});
                renderer->SetDebugTextureThumbnailRequests(0u, {});
            }
        };
    }

    void RenderGraphTextureWindow::UpdateSubresourceControls()
    {
        Vector<String> mip_items;
        Vector<String> slice_items;
        if (const auto *texture = [&]() -> const Render::RDG::RenderGraphTextureSnapshot *
            {
                for (const auto &candidate: _data_source->Snapshot()._textures)
                    if (candidate._name == _selected_resource_name) return &candidate;
                return nullptr;
            }(); texture != nullptr && texture->_has_physical_desc)
        {
            const auto &desc = texture->_physical_desc;
            for (u32 mip = 0u; mip < desc._mip_levels; ++mip) mip_items.emplace_back(std::format("Mip {}", mip));
            const u32 layer_count = desc._array_layers;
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
                if (candidate._name == _selected_resource_name) return &candidate;
            return nullptr;
        }();
        const bool is_depth = selected_texture != nullptr && selected_texture->_has_physical_desc &&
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
        _exposure_dropdown->SetInteractiveEnabled(!is_depth);
        _color_space_dropdown->SetInteractiveEnabled(!is_depth);
    }

    void RenderGraphTextureWindow::ApplyPreviewRequest()
    {
        auto *renderer = Render::RenderPipeline::Get().GetRenderer();
        if (renderer == nullptr) return;
        renderer->SetDebugTexturePreviewRequest(_selected_camera_runtime_id, _selected_resource_name,
            _has_selected_access ? _selected_pass_record_index : ~0u,
            _has_selected_access ? _selected_pass_name : String{}, _selected_pass_ordinal,
            _selected_access_index, _selected_access_is_output, _selected_mip_level, _selected_array_slice,
            _selected_display_mode, _selected_exposure_index, _selected_color_space_mode);
    }

    void RenderGraphTextureWindow::UpdateThumbnailRequests(bool capture_all)
    {
        auto *renderer = Render::RenderPipeline::Get().GetRenderer();
        if (renderer == nullptr || _selected_camera_runtime_id == 0u || !_thumbnails_active)
            return;
        const auto &snapshot = _data_source->Snapshot();
        Vector<const Render::RDG::RenderGraphTextureSnapshot *> candidates;
        if (_all_thumbnails_realtime || capture_all)
        {
            for (const auto &texture: snapshot._textures)
                candidates.emplace_back(&texture);
        }
        else
        {
            i32 first_row = 0;
            i32 last_row = _data_source->GetRowCount();
            _resource_table->GetVisibleRowRange(first_row, last_row);
            for (i32 row = first_row; row < last_row; ++row)
                if (const auto *texture = _data_source->GetTexture(row); texture != nullptr)
                    candidates.emplace_back(texture);
            if (!_pinned_resource_name.empty())
                for (const auto &texture: snapshot._textures)
                    if (texture._name == _pinned_resource_name &&
                        std::none_of(candidates.begin(), candidates.end(), [&texture](const auto *candidate)
                        {
                            return candidate->_name == texture._name;
                        }))
                        candidates.emplace_back(&texture);
        }
        Vector<Render::DebugTexturePreviewSelection> selections;
        for (const auto *texture: candidates)
        {
            if (texture == nullptr || !texture->_is_allocated || !texture->_has_physical_desc)
                continue;
            const auto &desc = texture->_physical_desc;
            if (desc._dimension != RHI::ETextureDimension::k2D || desc._sample_count != 1u ||
                !RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kSampled))
                continue;
            const bool is_depth = RHI::HasAnyFlags(RHI::GetFormatInfo(desc._format)._aspects, RHI::EFormatAspect::kDepth);
            const bool supported_depth = desc._format == RHI::EPixelFormat::kD16Unorm ||
                desc._format == RHI::EPixelFormat::kD24UnormS8Uint || desc._format == RHI::EPixelFormat::kD32Float ||
                desc._format == RHI::EPixelFormat::kD32FloatS8Uint;
            const bool supported_color = desc._format == RHI::EPixelFormat::kRGBA8Unorm ||
                desc._format == RHI::EPixelFormat::kRGBA8UnormSrgb || desc._format == RHI::EPixelFormat::kRGBA16Float;
            if (!supported_color && !(is_depth && supported_depth))
                continue;
            u32 name_matches = 0u;
            for (const auto &candidate: snapshot._textures)
                if (candidate._name == texture->_name)
                    ++name_matches;
            if (name_matches != 1u)
                continue;

            const Render::RDG::RenderGraphPassAccessSnapshot *last_access = nullptr;
            const Render::RDG::RenderGraphPassSnapshot *last_pass = nullptr;
            for (auto pass_iter = snapshot._passes.rbegin(); pass_iter != snapshot._passes.rend() && last_access == nullptr;
                 ++pass_iter)
            {
                for (auto access_iter = pass_iter->_accesses.rbegin(); access_iter != pass_iter->_accesses.rend(); ++access_iter)
                {
                    if (access_iter->_resource_name == texture->_name && access_iter->_is_output)
                    {
                        last_access = &*access_iter;
                        last_pass = &*pass_iter;
                        break;
                    }
                }
            }
            if (last_access != nullptr && last_access->_is_output &&
                last_access->_access._store == Render::ELoadStoreAction::kNotCare)
                continue;
            if (last_access == nullptr)
            {
                for (auto pass_iter = snapshot._passes.rbegin(); pass_iter != snapshot._passes.rend() && last_access == nullptr;
                     ++pass_iter)
                {
                    for (auto access_iter = pass_iter->_accesses.rbegin(); access_iter != pass_iter->_accesses.rend(); ++access_iter)
                    {
                        if (access_iter->_resource_name == texture->_name && !access_iter->_is_output)
                        {
                            last_access = &*access_iter;
                            last_pass = &*pass_iter;
                            break;
                        }
                    }
                }
            }
            if (last_access == nullptr || last_pass == nullptr)
                continue;
            selections.push_back({texture->_name, last_pass->_record_index, last_pass->_name,
                                  last_access->_access_index, last_access->_is_output});
        }
        renderer->SetDebugTextureThumbnailRequests(_selected_camera_runtime_id, std::move(selections), capture_all,
                                                   _all_thumbnails_realtime);
    }

    void RenderGraphTextureWindow::UpdateThumbnailImages()
    {
        auto *renderer = Render::RenderPipeline::Get().GetRenderer();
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
                    _status_text->SetText(std::format("Captured {} previewable of {} declared textures in one frame  |  {:.1f} KiB previews",
                        results.size(), _data_source->Snapshot()._textures.size(), static_cast<f32>(preview_bytes) / 1024.0f));
                else
                    _status_text->SetText(std::format("{}  |  {} previews / {} stale / {:.1f} KiB  |  {}",
                        capture_status, results.size(), stale_count, static_cast<f32>(preview_bytes) / 1024.0f,
                        _all_thumbnails_realtime ? "All realtime" : "Visible thumbnails, 4 frame cadence"));
            }
        }
    }

    void RenderGraphTextureWindow::Update(f32 dt)
    {
        DockWindow::Update(dt);
        if (!DockManager::Get().IsDockActive(GetType()->FullName()))
        {
            if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
            {
                renderer->SetDebugTexturePreviewFrozen(false);
                renderer->SetDebugTexturePreviewRequest(0u, {});
                renderer->SetDebugTextureThumbnailRequests(0u, {});
            }
            _is_frozen = false;
            _freeze_button->SetText("Freeze");
            _search_input->SetInteractiveEnabled(true);
            _source_dropdown->SetInteractiveEnabled(true);
            _mip_dropdown->SetInteractiveEnabled(true);
            _slice_dropdown->SetInteractiveEnabled(true);
            _display_mode_dropdown->SetInteractiveEnabled(true);
            _exposure_dropdown->SetInteractiveEnabled(true);
            _color_space_dropdown->SetInteractiveEnabled(true);
            _thumbnail_button->SetInteractiveEnabled(true);
            _all_realtime_button->SetInteractiveEnabled(true);
            _capture_all_button->SetInteractiveEnabled(true);
            _pin_button->SetInteractiveEnabled(true);
            _resource_table->SetInteractiveEnabled(true);
            _access_table->SetInteractiveEnabled(true);
            _observed_execution_id = 0u;
            _preview_widget->SetTexture(nullptr);
            _preview_texture = nullptr;
            _thumbnail_images.clear();
            _thumbnail_labels.clear();
            _thumbnail_texture_refs.clear();
            _thumbnail_content->ClearChildren();
            return;
        }

        auto *renderer = Render::RenderPipeline::Get().GetRenderer();
        if (renderer == nullptr)
        {
            _status_text->SetText("RenderPipeline renderer is unavailable");
            return;
        }
        const bool renderer_frozen = renderer->IsDebugTexturePreviewFrozen();
        if (_is_frozen != renderer_frozen)
        {
            _is_frozen = renderer_frozen;
            _freeze_button->SetText(_is_frozen ? "Live" : "Freeze");
            _search_input->SetInteractiveEnabled(!_is_frozen);
            _source_dropdown->SetInteractiveEnabled(!_is_frozen);
            _mip_dropdown->SetInteractiveEnabled(!_is_frozen);
            _slice_dropdown->SetInteractiveEnabled(!_is_frozen);
            _display_mode_dropdown->SetInteractiveEnabled(!_is_frozen);
            _exposure_dropdown->SetInteractiveEnabled(!_is_frozen);
            _color_space_dropdown->SetInteractiveEnabled(!_is_frozen);
            _thumbnail_button->SetInteractiveEnabled(!_is_frozen);
            _all_realtime_button->SetInteractiveEnabled(!_is_frozen);
            _capture_all_button->SetInteractiveEnabled(!_is_frozen);
            _pin_button->SetInteractiveEnabled(!_is_frozen);
            _resource_table->SetInteractiveEnabled(!_is_frozen);
            _access_table->SetInteractiveEnabled(!_is_frozen);
        }
        auto snapshots = renderer->GetRenderGraphDebugSnapshots();
        if (snapshots.empty())
        {
            _source_camera_ids.clear();
            _source_labels.clear();
            _source_dropdown->SetItems(Vector<String>{});
            _source_dropdown->SetDisplayText("No RenderGraph source");
            _resource_table->ClearSelection();
            _access_table->ClearSelection();
            _data_source->SetSnapshot(Render::RDG::RenderGraphDebugSnapshot{});
            _access_data_source->SetSnapshot(_data_source->Snapshot(), {});
            _resource_table->Refresh();
            _access_table->Refresh();
            _selected_camera_runtime_id = 0u;
            _selected_resource_name.clear();
            _has_selected_access = false;
            _capture_all_pending = false;
            _observed_execution_id = 0u;
            renderer->SetDebugTexturePreviewRequest(0u, {});
            renderer->SetDebugTextureThumbnailRequests(0u, {});
            renderer->SetDebugTexturePreviewFrozen(false);
            _is_frozen = false;
            _freeze_button->SetText("Freeze");
            _search_input->SetInteractiveEnabled(true);
            _source_dropdown->SetInteractiveEnabled(true);
            _mip_dropdown->SetInteractiveEnabled(true);
            _slice_dropdown->SetInteractiveEnabled(true);
            _display_mode_dropdown->SetInteractiveEnabled(true);
            _exposure_dropdown->SetInteractiveEnabled(true);
            _color_space_dropdown->SetInteractiveEnabled(true);
            _thumbnail_button->SetInteractiveEnabled(true);
            _all_realtime_button->SetInteractiveEnabled(true);
            _capture_all_button->SetInteractiveEnabled(true);
            _pin_button->SetInteractiveEnabled(true);
            _resource_table->SetInteractiveEnabled(true);
            _access_table->SetInteractiveEnabled(true);
            _preview_widget->SetTexture(nullptr);
            _preview_texture = nullptr;
            _thumbnail_images.clear();
            _thumbnail_labels.clear();
            _thumbnail_texture_refs.clear();
            _thumbnail_content->ClearChildren();
            _status_text->SetText(renderer->_is_use_render_graph
                ? "No RenderGraph execution snapshot has been published yet"
                : "RenderGraph is disabled on the active Renderer");
            return;
        }
        std::stable_sort(snapshots.begin(), snapshots.end(), [](const auto &lhs, const auto &rhs)
        {
            return lhs._camera_runtime_id < rhs._camera_runtime_id;
        });
        _source_camera_ids.clear();
        _source_labels.clear();
        for (const auto &source: snapshots)
        {
            _source_camera_ids.emplace_back(source._camera_runtime_id);
            _source_labels.emplace_back(std::format("{} ({})", source._camera_name, source._camera_runtime_id));
        }
        _source_dropdown->SetItems(_source_labels);
        auto selected_source = std::find_if(snapshots.begin(), snapshots.end(), [this](const auto &source)
        {
            return source._camera_runtime_id == _selected_camera_runtime_id;
        });
        if (selected_source == snapshots.end())
        {
            selected_source = std::max_element(snapshots.begin(), snapshots.end(), [](const auto &lhs, const auto &rhs)
            {
                return lhs._execution_id < rhs._execution_id;
            });
            _selected_camera_runtime_id = selected_source->_camera_runtime_id;
        }
        const i32 selected_index = static_cast<i32>(std::distance(snapshots.begin(), selected_source));
        _source_dropdown->SetSelectedIndex(selected_index, false);
        auto snapshot = *selected_source;
        if (!_is_frozen && snapshot._execution_id != 0u && snapshot._execution_id != _observed_execution_id)
        {
            _observed_execution_id = snapshot._execution_id;
            _data_source->SetSnapshot(std::move(snapshot));
            _thumbnail_execution_id = _data_source->Snapshot()._execution_id;
            UpdateSubresourceControls();
            _resource_table->Refresh();
            _access_data_source->SetSnapshot(_data_source->Snapshot(), _selected_resource_name);
            _access_table->Refresh();
            if (!_selected_resource_name.empty())
            {
                if (_has_selected_access)
                    ApplyPreviewRequest();
                else
                    ApplyPreviewRequest();
            }
            if (_thumbnails_active)
                UpdateThumbnailRequests(_capture_all_pending);
            _capture_all_pending = false;
        }
        else if (_is_frozen && snapshot._execution_id != 0u && snapshot._execution_id != _observed_execution_id)
        {
            const auto thumbnail_results = renderer->GetDebugTextureThumbnailResults();
            if (!thumbnail_results.empty() && thumbnail_results.front()._source_frame == snapshot._frame_index)
            {
                _observed_execution_id = snapshot._execution_id;
                _thumbnail_execution_id = snapshot._execution_id;
                _data_source->SetSnapshot(std::move(snapshot));
                _resource_table->Refresh();
                _access_data_source->SetSnapshot(_data_source->Snapshot(), _selected_resource_name);
                _access_table->Refresh();
            }
        }
        UpdateThumbnailImages();
        _preview_texture = renderer->GetDebugTexturePreview();
        _preview_widget->SetTexture(_preview_texture.get());
        if (_preview_texture == nullptr)
        {
            const auto &snapshot = _data_source->Snapshot();
            if (snapshot._execution_status != "Executed")
                _status_text->SetText(snapshot._execution_status);
            else if (snapshot._textures.empty())
                _status_text->SetText("RenderGraph executed without declared texture resources");
            else
                _status_text->SetText(_selected_resource_name.empty()
                    ? "Select a supported 2D texture to preview"
                    : std::format("No preview published for {}. Check the resource status.", _selected_resource_name));
        }
        else
        {
            const auto &snapshot = _data_source->Snapshot();
            const bool is_depth = std::any_of(snapshot._textures.begin(), snapshot._textures.end(), [this](const auto &texture)
            {
                return texture._name == _selected_resource_name && texture._has_physical_desc &&
                    RHI::HasAnyFlags(RHI::GetFormatInfo(texture._physical_desc._format)._aspects, RHI::EFormatAspect::kDepth);
            });
            const String depth_status = is_depth && !snapshot._depth_linearization_available
                ? "  |  Linear depth disabled: camera near/far unavailable" : String{};
            _status_text->SetText(std::format("{}Frame {}  |  Camera {}  |  {} textures  |  mip {} slice {}{}",
                _is_frozen ? "Frozen  |  " : "Live  |  ", _data_source->FrameIndex(), _data_source->CameraName(),
                _data_source->GetRowCount(), _selected_mip_level, _selected_array_slice, depth_status));
        }
    }
}
