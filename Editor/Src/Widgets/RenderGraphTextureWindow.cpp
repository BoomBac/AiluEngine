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
                if (!texture._is_allocated) return "Not allocated";
                if (NameCount(texture._name) > 1u) return "Ambiguous name";
                if (desc._dimension != RHI::ETextureDimension::k2D) return "Unsupported dimension";
                if (desc._sample_count != 1u) return "Unsupported MSAA";
                if (desc._array_layers != 1u) return "Unsupported subresource";
                if (desc._format != RHI::EPixelFormat::kRGBA8Unorm && desc._format != RHI::EPixelFormat::kRGBA16Float)
                    return "Unsupported format";
                if (!RHI::HasAnyFlags(desc._usage, RHI::ETextureUsage::kSampled)) return "Not sampleable";
                return "Previewable";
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
            renderer->SetDebugTexturePreviewRequest(0u, {});
        if (_preview_widget != nullptr)
            _preview_widget->SetTexture(nullptr);
        _preview_texture = nullptr;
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
            .Size({320.0f, 0.0f});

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
        _fit_button->OnMouseClick() += [this](UI::UIEvent &) { _preview_widget->Fit(); };
        _one_to_one_button->OnMouseClick() += [this](UI::UIEvent &) { _preview_widget->SetZoom(1.0f); };
        auto *list_access_split = list_panel->AddChild<UI::SplitView>();
        list_access_split->_is_horizontal = false;
        list_access_split->SetRatio(0.62f);
        list_access_split->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *resource_panel = list_access_split->AddChild<UI::VerticalBox>();
        resource_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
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
        access_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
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
            _has_selected_access = false;
            _access_table->ClearSelection();
            _access_data_source->SetSnapshot(_data_source->Snapshot(), _selected_resource_name);
            _access_table->Refresh();
            renderer->SetDebugTexturePreviewRequest(_selected_camera_runtime_id, _selected_resource_name);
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
            renderer->SetDebugTexturePreviewRequest(_selected_camera_runtime_id, _selected_resource_name,
                _selected_pass_record_index, _selected_pass_name, _selected_pass_ordinal,
                _selected_access_index, _selected_access_is_output);
        };
        _source_dropdown->_on_selected_changed += [this](i32 index)
        {
            if (index < 0 || index >= static_cast<i32>(_source_camera_ids.size()))
                return;
            _selected_camera_runtime_id = _source_camera_ids[static_cast<u32>(index)];
            _observed_execution_id = 0u;
            _selected_resource_name.clear();
            _has_selected_access = false;
            _resource_table->ClearSelection();
            _access_table->ClearSelection();
            if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
                renderer->SetDebugTexturePreviewRequest(0u, {});
        };
    }

    void RenderGraphTextureWindow::Update(f32 dt)
    {
        DockWindow::Update(dt);
        if (!DockManager::Get().IsDockActive(GetDockPersistenceId()))
        {
            if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
                renderer->SetDebugTexturePreviewRequest(0u, {});
            _preview_widget->SetTexture(nullptr);
            _preview_texture = nullptr;
            return;
        }

        auto *renderer = Render::RenderPipeline::Get().GetRenderer();
        if (renderer == nullptr)
            return;
        auto snapshots = renderer->GetRenderGraphDebugSnapshots();
        if (snapshots.empty())
            return;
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
        if (snapshot._execution_id != 0u && snapshot._execution_id != _observed_execution_id)
        {
            _observed_execution_id = snapshot._execution_id;
            _data_source->SetSnapshot(std::move(snapshot));
            _resource_table->Refresh();
            _access_data_source->SetSnapshot(_data_source->Snapshot(), _selected_resource_name);
            _access_table->Refresh();
            if (!_selected_resource_name.empty())
            {
                if (_has_selected_access)
                    renderer->SetDebugTexturePreviewRequest(_selected_camera_runtime_id, _selected_resource_name,
                        _selected_pass_record_index, _selected_pass_name, _selected_pass_ordinal,
                        _selected_access_index, _selected_access_is_output);
                else
                    renderer->SetDebugTexturePreviewRequest(_selected_camera_runtime_id, _selected_resource_name);
            }
        }
        _preview_texture = renderer->GetDebugTexturePreview();
        _preview_widget->SetTexture(_preview_texture.get());
        if (_preview_texture == nullptr)
            _status_text->SetText(_selected_resource_name.empty()
                ? "Select a supported 2D color texture to preview"
                : std::format("No preview published for {}. Check the resource status.", _selected_resource_name));
        else
            _status_text->SetText(std::format("Frame {}  |  Camera {}  |  {} textures",
                _data_source->FrameIndex(), _data_source->CameraName(), _data_source->GetRowCount()));
    }
}
