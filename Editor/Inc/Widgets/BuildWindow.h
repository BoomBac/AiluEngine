#pragma once

#include "Common/EditorProgressService.h"
#include "Common/EditorTaskService.h"
#include "Dock/DockWindow.h"
#include "generated/BuildWindow.gen.h"

namespace Ailu
{
    namespace UI
    {
        class Button;
        class Dropdown;
        class InputBlock;
        class ObjectAssetDropdown;
        class Text;
        class VerticalBox;
    }

    namespace Editor
    {
        ACLASS()
        class BuildWindow final : public DockWindow
        {
            GENERATED_BODY()

        public:
            BuildWindow();
            ~BuildWindow() override;
            void Update(f32 dt) override;

        private:
            void BuildUI();
            void RefreshProfiles();
            void RefreshAdditionalAssets();
            bool SaveAdditionalAssets(String &error);
            void StartBuild(bool run_after_build);
            void CancelBuild();
            void BrowseOutputDirectory();
            void OpenPublishedFolder();
            void PollTask();
            void ConsumeEvents();
            bool ResolvePublishedPackage();
            void LaunchPublishedPlayer();
            void SetStatus(const String &status);

            UI::Dropdown *_profile_dropdown = nullptr;
            UI::ObjectAssetDropdown *_widget_asset_dropdown = nullptr;
            UI::VerticalBox *_additional_assets_list = nullptr;
            UI::InputBlock *_output_input = nullptr;
            UI::Text *_target_text = nullptr;
            UI::Text *_summary_text = nullptr;
            UI::Text *_status_text = nullptr;
            UI::Button *_build_button = nullptr;
            UI::Button *_build_run_button = nullptr;
            UI::Button *_cancel_button = nullptr;
            UI::Button *_open_folder_button = nullptr;
            UI::Button *_browse_output_button = nullptr;
            Vector<String> _profile_names;
            Vector<String> _additional_assets;
            u64 _build_task_id = 0u;
            u64 _last_transcript_line_id = 0u;
            u64 _last_task_revision = 0u;
            String _report_path;
            String _last_diagnostic;
            WString _package_path;
            WString _published_player_path;
            bool _run_after_build = false;
            bool _task_finalized = false;
            bool _output_path_explicit = false;
            EditorProgressHandle _progress;
            Ref<int> _lifetime = MakeRef<int>(0);
        };
    }
}
