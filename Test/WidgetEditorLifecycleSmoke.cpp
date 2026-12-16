#include "WidgetEditorLifecycleSmoke.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#if defined(AILU_ENABLE_EDITOR_TEST_HARNESSES) && AILU_ENABLE_EDITOR_TEST_HARNESSES
#include "EditorApp.h"
#include "Assets/WidgetAsset.h"
#include "Assets/AssetHandlers.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "Editors/Widget/WidgetEditor.h"
#include "Widgets/AssetEditorRegistry.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "Project/ProjectManager.h"
#include "UI/WidgetEditing.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace Ailu::Tests::WidgetEditorLifecycleSmoke
{
    namespace
    {
        namespace fs = std::filesystem;
        using namespace Editor;
        using Value = AutomationValue;
        using Body = AutomationObject;
        using Array = AutomationArray;

        struct Receipt
        {
            fs::path _root;
            String _result = "RUNNING", _error;
            Array _checks;
            void Write() const
            {
                const Body report{{"result", Value(_result)}, {"error", Value(_error)}, {"checks", Value(_checks)},
                    {"validation_context", Value("approved_glue")}, {"visual_acceptance", Value("NOT_RUN")},
                    {"limits", Value("Real WidgetEditor/copied dispatch; no sanitizer/UAF proof, Scene/frame advancement or visual reacceptance.")}};
                const String json = AutomationJson::Write(Value(report));
                std::ofstream output(_root / "report.json", std::ios::binary | std::ios::trunc);
                output.write(json.data(), static_cast<std::streamsize>(json.size()));
                if (!output.good())
                {
                    throw std::runtime_error("Cannot write lifecycle report");
                }
            }
            void Check(bool passed, const String &name)
            {
                _checks.emplace_back(Value(Body{{"name", Value(name)}, {"passed", Value(passed)}}));
                Write();
                if (!passed)
                {
                    throw std::runtime_error(name);
                }
            }
        };

        struct ProbeState
        {
            u32 _opens = 0u, _closes = 0u, _destructions = 0u;
        };
        class Probe final : public WidgetEditor
        {
        public:
            explicit Probe(Ref<ProbeState> state) : _state(std::move(state)) {}
            ~Probe() override { ++_state->_destructions; }
        protected:
            bool OnOpen() override
            {
                ++_state->_opens;
                return WidgetEditor::OnOpen();
            }
            void OnClose() override
            {
                ++_state->_closes;
                WidgetEditor::OnClose();
            }
        private:
            Ref<ProbeState> _state;
        };
        struct Subscription
        {
            u64 _id = 0u;
            ~Subscription()
            {
                AssetSystem::Get().RemovePublishedListener(_id);
            }
        };

        void Publish(Receipt &receipt, const Guid &asset, const String &name)
        {
            auto &resources = AssetSystem::Get();
            Vector<WidgetValidationDiagnostic> diagnostics;
            const auto source = resources.GetHandle<WidgetAsset>(asset).ResolveMutableSnapshot();
            const Body rename{{"op", Value("rename")}, {"guid", Value(source->Root()->GuidValue().ToString())}, {"value", Value(name)}};
            auto candidate = PrepareWidgetAssetPatch(*source, AutomationJson::Write(Value(Array{Value(rename)})), diagnostics);
            receipt.Check(candidate != nullptr, "publication candidate is an isolated actual Widget snapshot");
            const auto handle = resources.GetHandle<Object>(asset);
            String error;
            receipt.Check(resources.Authoring().PublishEditedAsset(asset, candidate, resources.Authoring().EditState(asset)._revision, handle.GetRevision(), error),
                          "real ResourceMgr publication completed: " + error);
            receipt.Check(AssetSystem::Get().GetHandle<WidgetAsset>(asset).ResolveMutableSnapshot().get() == candidate.get(), "registered source is the actual published candidate");
        }

        const UI::UIElement *FindNamedElement(const UI::UIElement *element, StringView name)
        {
            if (element == nullptr || element->Name() == name)
            {
                return element;
            }
            for (const auto &child : element->GetChildren())
            {
                if (const auto *found = FindNamedElement(child.get(), name))
                {
                    return found;
                }
            }
            return nullptr;
        }

        void CheckAuthoredEditor(Receipt &receipt, const String &folder, const String &name, const String &root_name)
        {
            auto &resources = AssetSystem::Get();
            const auto record = resources.Database().Find("project://UI/" + name + ".alasset");
            receipt.Check(record.has_value(), "locate authored " + name);
            const auto source = resources.LoadSnapshot<WidgetAsset>(record->_guid);
            receipt.Check(source != nullptr && source->Root() != nullptr && source->Root()->Name() == root_name,
                          "load authored " + name + " with expected root");
            const Guid root_guid = source->Root()->GuidValue();
            const String source_body = SerializeWidgetAuthoringBody(*source);
            const auto *title = FindNamedElement(source->Root(), "TitleText");
            const auto *extra = FindNamedElement(source->Root(), "ExtraButton");
            const Guid title_guid = title != nullptr ? title->GuidValue() : Guid::EmptyGuid();
            const Guid extra_guid = extra != nullptr ? extra->GuidValue() : Guid::EmptyGuid();
            if (name == "ParkDashboard")
            {
                receipt.Check(title != nullptr && extra != nullptr, "HUD retains hand-edited TitleText and ExtraButton");
            }

            // Never modify the authored source. The fixture retains the real tree and its element identities.
            const String fixture_uri = "project://WidgetLifecycle/" + folder + "/" + name + ".alasset";
            receipt.Check(!resources.Database().Find(fixture_uri) && !std::filesystem::exists(AssetSystem::GetResSysPath(fixture_uri)),
                          "fixture does not overwrite " + name);
            auto fixture = MakeRef<WidgetAsset>(name);
            fixture->SetDesignSize(source->DesignSize());
            fixture->SetRoot(CloneUIElementTree(source->RootRef()));
            const auto created = resources.Authoring().CreateAndSave(fixture_uri, fixture);
            receipt.Check(created._success, "create isolated editor fixture for " + name);
            const Guid asset = created._guid;
            auto editor = std::dynamic_pointer_cast<WidgetEditor>(AssetEditorRegistry::Get().CreateEditor(asset));
            receipt.Check(editor != nullptr && editor->HasAsset() && editor->GetAssetGuid() == asset &&
                              editor->GetWidgetAsset() != nullptr && editor->GetWidgetAsset()->Root() != nullptr &&
                              editor->GetWidgetAsset()->Root()->GuidValue() == root_guid,
                          "registry opens real WidgetEditor with original root identity");
            auto *candidate = editor->GetAssetObject<WidgetAsset>();
            receipt.Check(candidate != nullptr && candidate->Root() != nullptr, "editor owns an editable WidgetAsset");
            const String edited_name = root_name + "Edited";
            candidate->Root()->Name(edited_name);
            receipt.Check(editor->PublishChanges() && editor->IsDirty(), "publish the real WidgetEditor edit session");
            editor->Close();
            editor.reset();

            // Reopening refreshes the designer's isolated tree from the published edit before Save synchronizes it.
            editor = std::dynamic_pointer_cast<WidgetEditor>(AssetEditorRegistry::Get().CreateEditor(asset));
            receipt.Check(editor != nullptr && editor->GetWidgetAsset() != nullptr && editor->GetWidgetAsset()->Root() != nullptr &&
                              editor->GetWidgetAsset()->Root()->Name() == edited_name && editor->Save(),
                          "save the edited WidgetAsset through the real WidgetEditor");
            editor->Close();
            editor.reset();

            const auto fixture_record = resources.Database().Find(asset);
            receipt.Check(fixture_record.has_value(), "locate saved fixture record");
            AssetPrepareContext prepare;
            prepare._record = &*fixture_record;
            prepare._system_path = AssetSystem::GetResSysPath(fixture_uri);
            WidgetAssetHandler widget_handler;
            IAssetHandler &handler = widget_handler;
            AssetLoadContext load;
            load._record = &*fixture_record;
            load._storage = &resources.Storage();
            load._resource_mgr = &resources;
            load._system_path = prepare._system_path;
            // Read and decode the saved document without requesting a global render-boundary reload.
            load._prepared = handler.Prepare(prepare);
            const auto loaded = handler.Load(load);
            const auto disk_asset = std::dynamic_pointer_cast<WidgetAsset>(loaded._object);
            receipt.Check(loaded && loaded._document_guid == asset && disk_asset != nullptr && disk_asset->Root() != nullptr &&
                              disk_asset->Root()->GuidValue() == root_guid && disk_asset->Root()->Name() == edited_name &&
                              (title_guid.IsEmpty() || disk_asset->Root()->FindChildByGuid(title_guid) != nullptr) &&
                              (extra_guid.IsEmpty() || disk_asset->Root()->FindChildByGuid(extra_guid) != nullptr),
                          "real WidgetAssetHandler reads persisted edit and identities from disk");
            auto reopened = std::dynamic_pointer_cast<WidgetEditor>(AssetEditorRegistry::Get().CreateEditor(asset));
            receipt.Check(reopened != nullptr && reopened->GetAssetGuid() == asset && reopened->GetWidgetAsset() != nullptr &&
                              reopened->GetWidgetAsset()->Root() != nullptr, "registry reopens saved WidgetEditor");
            const auto *saved_root = reopened->GetWidgetAsset()->Root();
            receipt.Check(saved_root->GuidValue() == root_guid && saved_root->Name() == edited_name &&
                              (title_guid.IsEmpty() || saved_root->FindChildByGuid(title_guid) != nullptr) &&
                              (extra_guid.IsEmpty() || saved_root->FindChildByGuid(extra_guid) != nullptr),
                          "saved editor retains root, edit and hand-edited element identities");
            reopened->Close();
            const auto original = resources.LoadSnapshot<WidgetAsset>(record->_guid);
            receipt.Check(original != nullptr && SerializeWidgetAuthoringBody(*original) == source_body,
                          "authored source remains unchanged");
        }
        void CopiedDispatch(Receipt &receipt, const Guid &asset, StringView mode)
        {
            auto state = MakeRef<ProbeState>();
            Scope<Probe> owner;
            bool armed = false, earlier_ran = false, later_ran = false;
            const auto target = AssetSystem::Get().GetHandle<Object>(asset);
            auto &registry = Ailu::AssetSystemTestAccess::Registry(AssetSystem::Get());
            // Ordered listener IDs ensure the mutator runs before the production editor callback in the copied batch.
            Subscription earlier{registry.AddPublishedListener([&](const AssetPublishedEvent &event)
            {
                if (!armed || event._asset._index != target._index || event._asset._slot_generation != target._slot_generation)
                {
                    return;
                }
                armed = false;
                earlier_ran = true;
                if (mode != "destroy")
                {
                    owner->Close();
                }
                if (mode == "reopen")
                {
                    receipt.Check(owner->Open(asset), "earlier listener reopens the same real editor");
                }
                else if (mode != "close")
                {
                    owner.reset();
                }
            })};
            owner = MakeScope<Probe>(state);
            receipt.Check(owner->Open(asset), "open real WidgetEditor before copied-dispatch " + String(mode));
            armed = true;
            Subscription later{registry.AddPublishedListener([&](const AssetPublishedEvent &event)
            {
                if (event._asset._index == target._index && event._asset._slot_generation == target._slot_generation)
                {
                    later_ran = true;
                }
            })};
            Publish(receipt, asset, "Copied-" + String(mode));
            receipt.Check(earlier_ran && later_ran, "real registry dispatch continues through earlier owner mutation and later observer");
            if (mode == "destroy" || mode == "close_destroy")
            {
                receipt.Check(owner == nullptr && state->_destructions == 1u && state->_opens == 1u,
                              "actual editor destroyed before its copied callback; no retained owner or refresh");
            }
            else if (mode == "close")
            {
                receipt.Check(!owner->HasAsset() && owner->GetWidgetAsset() == nullptr && state->_opens == 1u,
                              "copied callback does not refresh a closed real editor");
            }
            else
            {
                receipt.Check(state->_opens == 2u && owner->GetWidgetAsset() == owner->GetAssetObject<WidgetAsset>() && owner->GetEditSession()->_snapshot == AssetSystem::Get().GetHandle<WidgetAsset>(asset).ResolveMutableSnapshot(),
                              "reopen uses current source with exactly one fresh observation");
                Publish(receipt, asset, "AfterReopen");
                receipt.Check(state->_opens == 3u && owner->GetWidgetAsset() == owner->GetAssetObject<WidgetAsset>() && owner->GetEditSession()->_snapshot == AssetSystem::Get().GetHandle<WidgetAsset>(asset).ResolveMutableSnapshot(),
                              "subsequent publication refreshes reopened editor exactly once");
                owner->Close();
            }
        }
    }

    bool Run(EditorApp &app, const fs::path &fresh_output, const fs::path &expected_project)
    {
        Scope<Receipt> receipt;
        try
        {
            const fs::path legacy_allowed = fs::weakly_canonical(
                L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-ui");
            const fs::path merge_suite = fs::weakly_canonical(
                L"F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01");
            const fs::path project = fs::weakly_canonical(expected_project);
            const fs::path selected_task = project.parent_path();
            const String task_name = selected_task.filename().string();
            const bool safe_merge_task = selected_task.parent_path() == merge_suite && task_name.starts_with("widget-") &&
                task_name.size() <= 40u && std::all_of(task_name.begin(), task_name.end(), [](unsigned char value)
                    { return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '-'; });
            const fs::path game_creation_root = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/game-creation-toolkit/m5");
            const bool safe_game_creation_task = selected_task.parent_path() == game_creation_root && task_name.starts_with("ui-run-") &&
                task_name.size() > 7u && task_name.size() <= 48u && std::all_of(task_name.begin(), task_name.end(), [](unsigned char value)
                    { return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '-'; });
            const fs::path allowed = safe_game_creation_task ? selected_task : safe_merge_task ? selected_task : legacy_allowed;
            const fs::path root = fs::weakly_canonical(fresh_output);
            if (!expected_project.is_absolute() || !fresh_output.is_absolute() || project.filename() != "project" || project != allowed / "project" ||
                root.parent_path() != allowed || fs::exists(root) || !Application::IsMainThread() ||
                !ProjectManager::Get().HasOpenedProject() || !fs::equivalent(ProjectManager::Get().CurrentProject().RootDirectory(), project))
            {
                return false;
            }
            const String folder = root.filename().string();
            if (folder.empty() || !std::all_of(folder.begin(), folder.end(), [](unsigned char value)
                { return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '-' || value == '_'; }))
            {
                return false;
            }
            fs::create_directory(root);
            receipt = MakeScope<Receipt>();
            receipt->_root = root;
            receipt->Check(app.GetAutomationService() != nullptr && app.GetAutomationService()->IsReady(), "initialized actual Editor harness owner");
            auto &resources = AssetSystem::Get();
            if (safe_game_creation_task)
            {
                CheckAuthoredEditor(*receipt, folder, "ParkDashboard", "HudCanvas");
                CheckAuthoredEditor(*receipt, folder, "ParkPause", "MenuCanvas");
                receipt->_result = "PASS";
                receipt->Write();
                return true;
            }
            const String uri = "project://WidgetLifecycle/" + folder + "/Widget.alasset";
            receipt->Check(!resources.Database().Find(uri) && !fs::exists(AssetSystem::GetResSysPath(uri)), "fixture never overwrites existing asset");
            const auto created = resources.Authoring().CreateAndSave(uri, MakeRef<WidgetAsset>("Lifecycle"));
            receipt->Check(created._success, "create Widget through normal registered authoring handler");
            const Guid asset = created._guid;
            for (StringView mode : {"close", "destroy", "close_destroy", "reopen"})
            {
                CopiedDispatch(*receipt, asset, mode);
            }
            auto state = MakeRef<ProbeState>();
            Probe editor(state);
            for (u32 cycle = 0u; cycle < 4u; ++cycle)
            {
                receipt->Check(editor.Open(asset), "paired repeated Open/Close opens real editor");
                const u32 opens = state->_opens;
                Publish(*receipt, asset, "Repeat-" + std::to_string(cycle));
                receipt->Check(state->_opens == opens + 1u && editor.GetWidgetAsset() == editor.GetAssetObject<WidgetAsset>() && editor.GetEditSession()->_snapshot == resources.GetHandle<WidgetAsset>(asset).ResolveMutableSnapshot(),
                               "active publication refreshes exactly once after repeated open");
                editor.Close();
                Publish(*receipt, asset, "Closed-" + std::to_string(cycle));
                receipt->Check(state->_opens == opens + 1u && editor.GetWidgetAsset() == nullptr,
                               "closed publication never reopens or retains a source cache");
            }
            receipt->Check(state->_closes == 4u, "all paired Close operations reach real WidgetEditor cleanup");
            receipt->Check(editor.Open(asset) && editor.Save(), "open and save actual Widget baseline for saved-tree restoration");
            const auto saved_source = resources.GetHandle<WidgetAsset>(asset).ResolveMutableSnapshot();
            const String saved_name = saved_source->Root()->Name();
            editor.GetAssetObject<WidgetAsset>()->Root()->Name("DirtyCandidateBeforeTreeUndo");
            receipt->Check(editor.PublishChanges(), "publish a real dirty candidate while the editor tree is at its saved Undo baseline");
            const auto dirty_source = resources.GetHandle<WidgetAsset>(asset).ResolveMutableSnapshot();
            receipt->Check(dirty_source != saved_source && dirty_source->Root()->Name() == "DirtyCandidateBeforeTreeUndo" && editor.IsDirty(),
                           "dirty publication is independent from the retained exact saved source snapshot");
            const auto before_restoration = resources.GetHandle<WidgetAsset>(asset).GetRevision();
            editor.MarkDirty();
            const auto restored_source = resources.GetHandle<WidgetAsset>(asset).ResolveMutableSnapshot();
            receipt->Check(restored_source != dirty_source && restored_source->Root()->Name() == saved_name && !editor.IsDirty() &&
                               editor.GetEditSession()->_snapshot == restored_source && editor.GetAssetObject<WidgetAsset>() != restored_source.get() &&
                               resources.GetHandle<WidgetAsset>(asset).GetRevision() > before_restoration &&
                               dirty_source->Root()->Name() == "DirtyCandidateBeforeTreeUndo",
                           "saved-tree Undo publishes restored content, keeps old snapshot exact and acknowledges only the business edit revision");
            editor.Close();

            receipt->_result = "PASS";
            receipt->Write();
            return true;
        }
        catch (const std::exception &error)
        {
            if (receipt != nullptr)
            {
                receipt->_result = "FAIL";
                receipt->_error = error.what();
                try { receipt->Write(); } catch (...) {}
            }
            return false;
        }
    }
}
#endif
