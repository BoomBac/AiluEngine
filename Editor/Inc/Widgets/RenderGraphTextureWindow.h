#pragma once

#include "Dock/DockWindow.h"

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
        class RenderGraphTextureWindow final : public DockWindow
        {
        public:
            RenderGraphTextureWindow();
            ~RenderGraphTextureWindow() override;
            void Update(f32 dt) override;
            String GetDockPersistenceId() const override { return "Ailu.RenderGraphTextureWindow"; }

        private:
            class ResourceTableDataSource;
            void BuildUI();

            Scope<ResourceTableDataSource> _data_source;
            class PassAccessTableDataSource;
            Scope<PassAccessTableDataSource> _access_data_source;
            UI::UITableElement *_resource_table = nullptr;
            UI::UITableElement *_access_table = nullptr;
            TexturePreviewWidget *_preview_widget = nullptr;
            UI::Button *_fit_button = nullptr;
            UI::Button *_one_to_one_button = nullptr;
            UI::InputBlock *_search_input = nullptr;
            UI::Dropdown *_source_dropdown = nullptr;
            UI::Text *_status_text = nullptr;
            u64 _observed_execution_id = 0u;
            u64 _selected_camera_runtime_id = 0u;
            String _selected_resource_name;
            bool _has_selected_access = false;
            u32 _selected_pass_record_index = ~0u;
            String _selected_pass_name;
            u32 _selected_pass_ordinal = 0u;
            u32 _selected_access_index = 0u;
            bool _selected_access_is_output = false;
            Vector<u64> _source_camera_ids;
            Vector<String> _source_labels;
            Ref<Render::RenderTexture> _preview_texture;
        };
    }
}
