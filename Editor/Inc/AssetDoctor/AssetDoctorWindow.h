#pragma once
#include "AssetDoctor/AssetDoctorReport.h"
#include "Common/EditorProgressService.h"
#include "Framework/Common/JobSystem.h"
#include "Dock/DockWindow.h"
#include "generated/AssetDoctorWindow.gen.h"
namespace Ailu
{
    namespace UI
    {
        class InputBlock;
        class Dropdown;
        class Text;
        class Button;
        class VerticalBox;
        class UITableElement;
    }
    namespace Editor
    {
    class AssetDoctorDataSource;
    struct AssetDoctorLoadState;
    ACLASS()
    class AssetDoctorWindow final : public DockWindow
    {
        GENERATED_BODY()
    public:
        AssetDoctorWindow();
        ~AssetDoctorWindow() override;
        void Update(f32 dt) override;
        void TickBackground(f32 dt) override;
        void RequestClose() override;
    private:
        void BuildUI();
        void SynchronizeProject();
        void StartScan();
        void CancelScan(bool discard = false);
        void PollTask();
        void PollReport();
        void LoadReport();
        void RefreshRows();
        void RefreshDetails();
        void SetStatus(const String &message);
        void OpenReport();
        void RevealFinding();
        void QueryGuid(bool follow);
        WString CurrentProjectPath() const;
        UI::InputBlock *_python = nullptr, *_engine = nullptr, *_output = nullptr, *_graph = nullptr, *_report_input = nullptr, *_filter = nullptr, *_guid_input = nullptr;
        UI::Dropdown *_severity = nullptr, *_direction = nullptr;
        UI::Text *_project_label = nullptr, *_status = nullptr, *_summary = nullptr;
        UI::Button *_scan = nullptr, *_cancel = nullptr, *_load = nullptr, *_open = nullptr, *_reveal = nullptr, *_follow = nullptr;
        UI::UITableElement *_table = nullptr, *_detail_table = nullptr;
        Scope<AssetDoctorDataSource> _findings_source, _details_source;
        Vector<i32> _visible;
        AssetDoctorReport _report;
        Scope<WaitHandle> _load_job;
        Ref<AssetDoctorLoadState> _load_state;
        EditorProgressHandle _progress;
        WString _project_file, _scan_project, _run_directory, _loaded_report_path, _verified_engine;
        u64 _task_id = 0u;
        bool _accept_result = false;
        bool _has_report = false;
        i32 _selected = -1;
        String _selected_guid, _follow_guid;
        Vector<String> _detail_targets, _visited;
    };
}
}
