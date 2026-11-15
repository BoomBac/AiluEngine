#pragma once

#include "Dock/DockWindow.h"
#include "generated/RenderGraphTextureWindow.gen.h"

namespace Ailu
{
    namespace UI
    {
        class Image;
        class InputBlock;
        class Dropdown;
        class Button;
        class Text;
        class UITableElement;
        class ScrollView;
        class VerticalBox;
        class Image;
    }

    namespace Editor
    {
        class TexturePreviewWidget;
    }

    namespace Render
    {
        class RenderTexture;
    }

    namespace Editor
    {
        ACLASS()
        class RenderGraphTextureWindow final : public DockWindow
        {
            GENERATED_BODY()
        public:
            RenderGraphTextureWindow();
            ~RenderGraphTextureWindow() override;
            void Update(f32 dt) override;
            String GetDockPersistenceId() const override { return "Ailu.RenderGraphTextureWindow"; }

            bool AutomationSelectResource(StringView resource_name);
            void AutomationSetThumbnailMode(bool all_realtime, bool capture_all = false);
            void AutomationCancelThumbnailRequests();
            void AutomationSetFrozen(bool frozen);
            const String &AutomationSelectedResource() const { return _selected_resource_name; }

        private:
            class ResourceTableDataSource;
            void BuildUI();
            void UpdateSubresourceControls();
            void ApplyPreviewRequest();
            void UpdateThumbnailRequests(bool capture_all = false);
            void UpdateThumbnailImages();

            Scope<ResourceTableDataSource> _data_source;
            class PassAccessTableDataSource;
            Scope<PassAccessTableDataSource> _access_data_source;
            UI::UITableElement *_resource_table = nullptr;
            UI::UITableElement *_access_table = nullptr;
            TexturePreviewWidget *_preview_widget = nullptr;
            UI::Button *_fit_button = nullptr;
            UI::Button *_one_to_one_button = nullptr;
            UI::Button *_freeze_button = nullptr;
            UI::Button *_thumbnail_button = nullptr;
            UI::Button *_all_realtime_button = nullptr;
            UI::Button *_capture_all_button = nullptr;
            UI::Button *_pin_button = nullptr;
            UI::InputBlock *_search_input = nullptr;
            UI::Dropdown *_source_dropdown = nullptr;
            UI::Dropdown *_mip_dropdown = nullptr;
            UI::Dropdown *_slice_dropdown = nullptr;
            UI::Dropdown *_display_mode_dropdown = nullptr;
            UI::Dropdown *_exposure_dropdown = nullptr;
            UI::Dropdown *_color_space_dropdown = nullptr;
            UI::Text *_status_text = nullptr;
            UI::ScrollView *_thumbnail_scroll = nullptr;
            UI::VerticalBox *_thumbnail_content = nullptr;
            u64 _observed_execution_id = 0u;
            u64 _selected_camera_runtime_id = 0u;
            String _selected_resource_name;
            String _pinned_resource_name;
            bool _has_selected_access = false;
            u32 _selected_pass_record_index = ~0u;
            String _selected_pass_name;
            u32 _selected_pass_ordinal = 0u;
            u32 _selected_access_index = 0u;
            u32 _selected_mip_level = 0u;
            u32 _selected_array_slice = 0u;
            u32 _selected_display_mode = 0u;
            u32 _selected_exposure_index = 2u;
            u32 _selected_color_space_mode = 0u;
            Vector<u32> _display_mode_values;
            bool _selected_access_is_output = false;
            bool _is_frozen = false;
            bool _thumbnails_active = false;
            bool _all_thumbnails_realtime = false;
            bool _capture_all_pending = false;
            Vector<u64> _source_camera_ids;
            Vector<String> _source_labels;
            HashMap<String, UI::Image *> _thumbnail_images;
            HashMap<String, UI::Text *> _thumbnail_labels;
            Vector<Ref<Render::RenderTexture>> _thumbnail_texture_refs;
            u64 _thumbnail_execution_id = 0u;
            Ref<Render::RenderTexture> _preview_texture;
        };
    }
}
