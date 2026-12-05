#include "AnimationEditorLifecycleSmoke.h"
#if defined(AILU_ENABLE_EDITOR_TEST_HARNESSES) && AILU_ENABLE_EDITOR_TEST_HARNESSES
#include "EditorApp.h"
#include "Assets/Asset.h"
#include "Automation/AutomationAnimationService.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "Editors/AnimationClipEditor.h"
#include "Editors/AnimationControllerEditor.h"
#include "Editors/BlendSpaceAssetEditor.h"
#include "Framework/Common/ResourceMgr.h"
#include "Project/ProjectManager.h"
#include "Render/Texture.h"

#include <algorithm>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace Ailu::Tests
{
    // M1 BlendSpace friend scope approved by Integration 3bcdbd27. Shared target and joined safe-point hook remain pending; NOT_RUN.
    struct AnimationEditorLifecycleAccess
    {
        static Object *Cached(Editor::AnimationClipEditor &editor) { return editor._clip; }
        static Object *Cached(Editor::AnimationControllerEditor &editor) { return editor._controller; }
        static Object *Cached(Editor::BlendSpaceAssetEditor &editor) { return editor._blend_space; }
        static bool WorkingCopy(Editor::AnimationClipEditor &) { return true; }
        static bool WorkingCopy(Editor::BlendSpaceAssetEditor &) { return true; }
        static bool WorkingCopy(Editor::AnimationControllerEditor &editor)
        {
            return editor._controller != nullptr && editor._editing_states.size() == 1u && editor._editing_states[0]._name == "GameplayIdle" &&
                   editor._editing_states[0]._speed == editor._controller->States()[0]._speed;
        }
        static void Dirty(Editor::AnimationClipEditor &editor)
        {
            editor._clip->AddEvent({0.1f, AnimationEventNameHash("LifecycleDirty"), EAnimationEventKind::kGameplay});
            editor.MarkDirty();
        }
        static void Dirty(Editor::AnimationControllerEditor &editor)
        {
            editor._editing_states[0]._speed = 1.75f;
            editor.MarkDirty();
        }
        static void Dirty(Editor::BlendSpaceAssetEditor &editor)
        {
            editor._blend_space->Samples()[0]._position.x = 0.125f;
            editor.MarkDirty();
        }
    };
}

namespace Ailu::Tests::AnimationEditorLifecycleSmoke
{
    namespace
    {
        namespace fs = std::filesystem;
        using namespace Editor;
        using Value = AutomationValue;
        using Body = AutomationObject;
        using Array = AutomationArray;
        using Access = AnimationEditorLifecycleAccess;

        struct Receipt
        {
            fs::path _root;
            String _phase = "setup", _result = "RUNNING", _error;
            String _expected_project, _expected_tests, _actual_project;
            Array _checks, _operations;
            void Write() const
            {
                const Body report{{"result", Value(_result)}, {"phase", Value(_phase)}, {"error", Value(_error)},
                    {"expected_project", Value(_expected_project)}, {"expected_tests", Value(_expected_tests)}, {"actual_project", Value(_actual_project)},
                    {"checks", Value(_checks)}, {"operations", Value(_operations)}, {"visual_acceptance", Value("NOT_RUN")},
                    {"callback_oracle", Value("Probe counts base AssetEditor OnAssetReloaded only; real editor cache/working-copy assertions are separate.")},
                    {"limits", Value("No internal-lambda invocation counter or UAF proof; no Scene/render advancement, capture, or B1 visual acceptance.")}};
                const String text = AutomationJson::Write(Value(report));
                std::ofstream output(_root / "report.json", std::ios::binary | std::ios::trunc);
                output.write(text.data(), static_cast<std::streamsize>(text.size()));
                if (!output.good())
                    throw std::runtime_error("Cannot write lifecycle report.json");
            }
            void Check(bool passed, const String &name)
            {
                _checks.emplace_back(Value(Body{{"phase", Value(_phase)}, {"name", Value(name)}, {"passed", Value(passed)}}));
                Write();
                if (!passed)
                    throw std::runtime_error(name);
            }
            void Note(const String &operation)
            {
                _operations.emplace_back(Value(Body{{"phase", Value(_phase)}, {"method", Value(operation)}}));
                Write();
            }
        };

        AutomationResult Invoke(EditorAutomationService &service, Receipt &receipt, StringView method, Body arguments)
        {
            AutomationRequest request;
            request._method = method;
            request._arguments = std::move(arguments);
            const auto policy = AutomationPermissionSet::All();
            EditorAutomationContext context;
            context._request = &request._context;
            context._policy = &policy;
            context._registry = &service.Registry();
            auto result = service.Registry().Invoke(method, context, request._arguments);
            receipt._operations.emplace_back(Value(Body{{"phase", Value(receipt._phase)}, {"method", Value(String(method))},
                {"arguments", Value(request._arguments)}, {"success", Value(result._success)}, {"error_code", Value(result._error._code)},
                {"data", result._data}}));
            receipt.Write();
            return result;
        }

        Body Inspect(EditorAutomationService &service, Receipt &receipt, Asset &asset)
        {
            const auto result = Invoke(service, receipt, "animation.inspect", {{"asset_guid", Value(asset.GetGuid().ToString())}});
            receipt.Check(result._success && result._data.IsObject(), "public inspect returns live authored animation");
            return result._data.AsObject();
        }

        Asset *Create(EditorAutomationService &service, Receipt &receipt, const String &kind, const String &uri, Body body)
        {
            auto &resources = ResourceMgr::Get();
            receipt.Check(resources.GetAsset(uri) == nullptr && !fs::exists(ResourceMgr::GetResSysPath(uri)),
                          "fresh URI cannot overwrite an existing asset: " + uri);
            const Body args = kind == "sprite" ? Body{{"kind", Value(kind)}, {"asset_path", Value(uri)}, {"texture_guid", body.at("texture_guid")},
                {"size", Value(1.0f)}} : Body{{"kind", Value(kind)}, {"asset_path", Value(uri)},
                {"animation", Value(std::move(body))}};
            const auto created = Invoke(service, receipt, "asset.create", args);
            receipt.Check(created._success && resources.GetAsset(uri) != nullptr, "public asset.create persists " + kind);
            return resources.GetAsset(uri);
        }

        struct ProbeState { u32 _callbacks = 0u, _opens = 0u, _closes = 0u; };
        class Probe final : public AssetEditor
        {
        public:
            explicit Probe(std::shared_ptr<ProbeState> state) : AssetEditor("Animation lifecycle probe", {180.0f, 100.0f}), _state(std::move(state)) {}
            bool _fail_open = false;
            Object *_cached = nullptr;
        protected:
            bool OnOpen() override
            {
                ++_state->_opens;
                _cached = _fail_open || GetAsset() == nullptr ? nullptr : GetAsset()->_p_obj.get();
                return !_fail_open;
            }
            void OnClose() override { ++_state->_closes; _cached = nullptr; }
            void OnAssetReloaded() override
            {
                ++_state->_callbacks;
                _cached = GetAsset() != nullptr ? GetAsset()->_p_obj.get() : nullptr;
            }
        private:
            std::shared_ptr<ProbeState> _state;
        };

        template<typename T>
        Body PatchOperation(const Guid &clip)
        {
            if constexpr (std::is_same_v<T, AnimationClipEditor>)
                return {{"op", Value("set_fps")}, {"fps", Value(6.0f)}};
            else if constexpr (std::is_same_v<T, AnimationControllerEditor>)
                return {{"op", Value("set_state")}, {"name", Value("GameplayIdle")}, {"speed", Value(1.25f)}};
            else
                return {{"op", Value("replace_sample")}, {"position", Value(Array{Value(1.0f), Value(0.0f)})},
                    {"sample", Value(Body{{"clip", Value(clip.ToString())}, {"position", Value(Array{Value(1.0f), Value(0.0f)})}})}};
        }

        AutomationResult Patch(EditorAutomationService &service, Receipt &receipt, Asset &asset, const Body &operation)
        {
            const auto inspected = Inspect(service, receipt, asset);
            return Invoke(service, receipt, "animation.patch", {{"asset_guid", Value(asset.GetGuid().ToString())},
                {"expected_revision", inspected.at("revision")}, {"expected_snapshot_revision", inspected.at("snapshot_revision")},
                {"operations", Value(Array{Value(operation)})}});
        }

        void SaveClosed(EditorAutomationService &service, Receipt &receipt, Asset &asset)
        {
            const auto result = Invoke(service, receipt, "asset.save", {{"asset_guid", Value(asset.GetGuid().ToString())},
                {"expected_revision", Value(asset.GetRevision())}});
            receipt.Check(result._success, "public asset.save persists while editors are closed");
        }

        template<typename T>
        void CheckEditor(EditorAutomationService &service, Receipt &receipt, Asset &asset, Asset &wrong_type, const Guid &clip, StringView type)
        {
            receipt._phase = String(type) + ".construct";
            receipt.Note("construct real editor and independent base Probe without attaching either to Dock");
            T editor;
            auto state = std::make_shared<ProbeState>();
            auto probe = std::make_unique<Probe>(state);
            const auto operation = PatchOperation<T>(clip);
            try
            {
                receipt._phase = String(type) + ".clean";
                const Type *expected = nullptr;
                if constexpr (std::is_same_v<T, AnimationClipEditor>)
                    expected = AnimationClip::StaticType();
                else if constexpr (std::is_same_v<T, AnimationControllerEditor>)
                    expected = AnimationControllerAsset::StaticType();
                else
                    expected = BlendSpaceAsset::StaticType();
                receipt.Check(asset._asset_type == expected, "domain fixture uses the exact expected native animation asset type");
                receipt.Check(editor.Open(&asset) && probe->Open(&asset), "real editor and independent base Probe open the same asset");
                const auto opens = state->_opens, closes = state->_closes;
                probe->_fail_open = true;
                for (u32 index = 0u; index < 3u; ++index)
                    receipt.Check(editor.Open(&asset) && probe->Open(&asset), "same-asset repeated Open succeeds without rerunning OnOpen");
                probe->_fail_open = false;
                receipt.Check(state->_opens == opens && state->_closes == closes && Access::WorkingCopy(editor),
                              "same-asset Open is idempotent and Controller retains authored state name");
                const Ref<Object> previous = asset._p_obj;
                const auto before_publication = state->_callbacks;
                const auto patch = Patch(service, receipt, asset, operation);
                receipt.Check(patch._success && asset.IsDirty() && state->_callbacks == before_publication + 1u && asset._p_obj != previous &&
                              Access::Cached(editor) == asset._p_obj.get() &&
                              probe->_cached == asset._p_obj.get() && Access::WorkingCopy(editor),
                              "clean patch marks dirty, notifies Probe exactly once, and refreshes real cache/working copy");
                const auto patched_body = Inspect(service, receipt, asset).at("animation");
                if constexpr (std::is_same_v<T, AnimationClipEditor>)
                    receipt.Check(patched_body.AsObject().at("fps").AsFloat() == 6.0, "Clip cache observes requested patched FPS");
                else if constexpr (std::is_same_v<T, AnimationControllerEditor>)
                    receipt.Check(patched_body.AsObject().at("states").AsArray()[0].AsObject().at("speed").AsFloat() == 1.25,
                                  "Controller cache and working copy observe requested speed");
                else
                    receipt.Check(patched_body.AsObject().at("samples").AsArray()[1].AsObject().at("clip").AsString() == clip.ToString(),
                                  "BlendSpace cache observes the patched actual Clip reference");
                receipt.Check(editor.Save(), "real editor Save persists published candidate");
                const auto before_reload = state->_callbacks;
                receipt.Note("ResourceMgr.ReloadAsset after editor Save");
                receipt.Check(ResourceMgr::Get().ReloadAsset(&asset) && state->_callbacks == before_reload + 1u,
                              "one explicit Reload produces exactly one Probe OnAssetReloaded despite repeated Open");
                receipt.Check(Access::Cached(editor) == asset._p_obj.get() && Access::WorkingCopy(editor) &&
                              Inspect(service, receipt, asset).at("animation") == patched_body,
                              "saved/reloaded real editor retains complete authored content and names");
                receipt._phase = String(type) + ".dirty";
                Access::Dirty(editor);
                receipt.Note("friend accessor edits real editor data and calls its MarkDirty");
                const auto dirty_body = Inspect(service, receipt, asset).at("animation");
                receipt.Check(editor.IsDirty() && editor.Open(&asset) && Inspect(service, receipt, asset).at("animation") == dirty_body,
                              "same-asset Open preserves real dirty working copy");
                const auto rejected = Patch(service, receipt, asset, operation);
                receipt.Check(!rejected._success && rejected._error._code == "asset_conflict" &&
                              Inspect(service, receipt, asset).at("animation") == dirty_body,
                              "public patch rejects dirty editor without losing its edits");
                receipt.Check(editor.Save(), "real editor Save persists its dirty authored edits");
                const auto dirty_reload_count = state->_callbacks;
                receipt.Note("ResourceMgr.ReloadAsset after dirty editor Save");
                receipt.Check(ResourceMgr::Get().ReloadAsset(&asset) && state->_callbacks == dirty_reload_count + 1u &&
                              Inspect(service, receipt, asset).at("animation") == dirty_body && Access::WorkingCopy(editor),
                              "disk reload retains saved dirty edits with one base Probe notification");
                editor.Close();
                receipt.Note("real editor Close after dirty Save");
                receipt.Check(editor.Open(&asset) && Access::Cached(editor) == asset._p_obj.get() && Access::WorkingCopy(editor) &&
                              Inspect(service, receipt, asset).at("animation") == dirty_body,
                              "Close/Open preserves saved real editor edits and Controller name");
                receipt._phase = String(type) + ".close_open";
                for (u32 index = 0u; index < 2u; ++index)
                {
                    editor.Close();
                    probe->Close();
                    receipt.Note("real editor and Probe Close cycle " + std::to_string(index));
                    const auto count = state->_callbacks;
                    const Ref<Object> retained = asset._p_obj;
                    receipt.Check(Access::Cached(editor) == nullptr && probe->_cached == nullptr, "Close clears both actual editor and Probe cached pointers");
                    receipt.Check(Patch(service, receipt, asset, operation)._success, "publication succeeds while both editors are closed");
                    SaveClosed(service, receipt, asset);
                    receipt.Check(ResourceMgr::Get().ReloadAsset(&asset) && state->_callbacks == count && Access::Cached(editor) == nullptr &&
                                  probe->_cached == nullptr, "closed editors receive no OnAssetReloaded and cannot recover cached pointer");
                    receipt.Check(editor.Open(&asset) && probe->Open(&asset) && Access::Cached(editor) == asset._p_obj.get() && Access::WorkingCopy(editor),
                                  "cyclic Close/Open observes latest saved source and preserved state name");
                }
                editor.Close();
                probe->Close();
                receipt.Note("close real editor and Probe before destruction/failure tests");
                receipt._phase = String(type) + ".destruction";
                const auto destruction_count = state->_callbacks;
                {
                    auto dying = std::make_unique<Probe>(state);
                    receipt.Check(dying->Open(&asset) && dying->Open(&asset), "destructor Probe repeats same-asset Open");
                    dying.reset(); // Deliberately no Close: exercise the actual base destructor subscription removal.
                }
                receipt.Note("Probe destructor without Close");
                receipt.Check(Patch(service, receipt, asset, operation)._success, "publication after Probe destruction succeeds");
                SaveClosed(service, receipt, asset);
                receipt.Check(ResourceMgr::Get().ReloadAsset(&asset) && state->_callbacks == destruction_count,
                              "destroyed Probe has no observable callback on later publication/reload");
                receipt._phase = String(type) + ".failed_open";
                receipt.Check(probe->Open(&asset), "failure Probe opens a legal asset before explicit Close");
                probe->Close();
                probe->_fail_open = true;
                receipt.Check(!probe->Open(&asset) && probe->GetAsset() == nullptr && probe->_cached == nullptr,
                              "OnOpen failure after explicit Close leaves no asset or cached pointer");
                receipt.Check(editor.Open(&asset) && !editor.Open(&wrong_type) && editor.GetAsset() == nullptr && Access::Cached(editor) == nullptr,
                              "actual editor rejects wrong exact asset type and clears its cache");
                const auto failed_count = state->_callbacks;
                probe.reset(); // Failure cleanup is also tested through the base destructor without a final explicit Close.
                receipt.Note("failed-open Probe destructor");
                receipt.Check(Patch(service, receipt, asset, operation)._success, "publication after failed Open succeeds");
                SaveClosed(service, receipt, asset);
                receipt.Check(ResourceMgr::Get().ReloadAsset(&asset) && state->_callbacks == failed_count && Access::Cached(editor) == nullptr,
                              "failed-open destruction detaches callbacks and cannot restore real editor cache");
                receipt._phase = String(type) + ".copied_callback";
                auto copied_state = std::make_shared<ProbeState>();
                std::unique_ptr<Probe> copied;
                bool armed = true;
                auto &registry = ResourceMgr::Get().GetMutableAssetRegistry();
                const auto handle = ResourceMgr::Get().GetOrCreateAssetHandle<Object>(asset.GetGuid());
                const u64 listener = registry.AddPublishedListener([&](const AssetPublishedEvent &event)
                {
                    if (armed && event._asset._index == handle._index && event._asset._slot_generation == handle._slot_generation)
                    {
                        armed = false;
                        copied.reset(); // Earlier owner-thread callback invalidates a later, already-copied callback's weak guard.
                    }
                });
                struct ListenerGuard { AssetRegistry &_registry; u64 _id; ~ListenerGuard() { _registry.RemovePublishedListener(_id); } };
                ListenerGuard guard{registry, listener};
                copied = std::make_unique<Probe>(copied_state);
                receipt.Check(copied->Open(&asset), "Probe subscribes after the fixture-owned earlier destruction callback");
                const auto copied_count = copied_state->_callbacks;
                receipt.Check(Patch(service, receipt, asset, operation)._success && !armed && copied == nullptr && copied_state->_callbacks == copied_count,
                              "earlier callback destroys Probe during copied dispatch; its copied callback emits no later notification");
                SaveClosed(service, receipt, asset);
                receipt.Check(ResourceMgr::Get().ReloadAsset(&asset) && copied_state->_callbacks == copied_count,
                              "destroyed copied-dispatch Probe remains detached on later explicit reload");
                editor.Close();
                receipt.Note("final real editor Close; earlier publication listener removed by local guard");
            }
            catch (...)
            {
                if (probe)
                    probe->Close();
                editor.Close();
                throw;
            }
        }
    }

    bool Run(Editor::EditorApp &app, const fs::path &fresh_output, const fs::path &expected_project)
    {
        std::unique_ptr<Receipt> receipt;
        try
        {
            if (!expected_project.is_absolute())
                return false;
            const fs::path suite_tests = fs::weakly_canonical(
                L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204");
            const fs::path project = fs::weakly_canonical(expected_project);
            const fs::path allowed = project.parent_path();
            const auto task_relative = allowed.lexically_relative(suite_tests);
            const String task_name = task_relative.generic_string();
            const bool task_name_valid = !task_name.empty() && task_name.size() <= 40u && task_name.front() >= 'a' && task_name.front() <= 'z' &&
                std::all_of(task_name.begin(), task_name.end(), [](unsigned char value)
                    { return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '-'; });
            if (!task_name_valid || project.filename() != L"project" || !fs::is_directory(project))
                return false;
            // Canonical parents prevent an output junction from escaping this explicitly selected task's test root.
            const fs::path root = fs::weakly_canonical(fs::absolute(fresh_output));
            const auto relative = root.lexically_relative(allowed);
            const auto project_relative = root.lexically_relative(project);
            const bool inside_project = !project_relative.empty() && !project_relative.is_absolute() && *project_relative.begin() != "..";
            if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." || root == allowed || inside_project || fs::exists(root))
                return false; // Never write outside the selected task's fresh artifact directory, or into its project source tree.
            // Reject a mismatched runner project before even creating a report directory in that selected task.
            if (!Application::IsMainThread() || !ProjectManager::Get().HasOpenedProject() ||
                !fs::equivalent(ProjectManager::Get().CurrentProject().RootDirectory(), project))
                return false;
            fs::create_directories(root);
            receipt = std::make_unique<Receipt>();
            receipt->_root = root;
            receipt->_expected_project = PathUtils::ToUtf8(project);
            receipt->_expected_tests = PathUtils::ToUtf8(allowed);
            receipt->Write();
            receipt->Check(Application::IsMainThread(), "fixture runs on initialized Editor owner thread at Integration safe point");
            receipt->Check(ProjectManager::Get().HasOpenedProject(), "fixture requires an opened isolated project");
            receipt->_actual_project = PathUtils::ToUtf8(ProjectManager::Get().CurrentProject().RootDirectory());
            receipt->Check(fs::equivalent(ProjectManager::Get().CurrentProject().RootDirectory(), project),
                           "CurrentProject root strictly matches the explicitly supplied runner manifest.project");
            auto *service = app.GetAutomationService();
            receipt->Check(service != nullptr && service->IsReady(), "use the initialized EditorApp Automation service and existing registrations");
            const String folder = root.filename().string();
            receipt->Check(!folder.empty() && std::all_of(folder.begin(), folder.end(), [](unsigned char value)
                { return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') || (value >= '0' && value <= '9') || value == '-' || value == '_'; }),
                "run folder is an explicit safe asset-path segment");
            auto &resources = ResourceMgr::Get();
            Vector<String> textures;
            for (auto iterator = resources.Begin(); iterator != resources.End(); ++iterator)
            {
                const auto &asset = iterator->second;
                if (asset->_asset_type == Render::Texture2D::StaticType() &&
                    (asset->_asset_path.starts_with("engine://") || asset->_asset_path.starts_with("editor://")))
                    textures.push_back(asset->_asset_path);
            }
            std::sort(textures.begin(), textures.end());
            Guid texture;
            for (const auto &uri : textures)
            {
                receipt->Note("try mounted Texture2D in URI order: " + uri);
                if (resources.Load<Render::Texture2D>(uri) != nullptr)
                {
                    texture = resources.GetAsset(uri)->GetGuid();
                    break;
                }
            }
            receipt->Check(!texture.IsEmpty(), "first available mounted Engine/Editor Texture2D resolves through ResourceMgr");
            const String prefix = "project://AnimationLifecycle/" + folder + "/";
            Array sprites;
            Asset *wrong_type = nullptr;
            for (u32 index = 0u; index < 3u; ++index)
            {
                auto *sprite = Create(*service, *receipt, "sprite", prefix + "Frame" + std::to_string(index) + ".alasset",
                                      {{"texture_guid", Value(texture.ToString())}});
                sprites.emplace_back(Value(sprite->GetGuid().ToString()));
                wrong_type = sprite;
            }
            Asset *clip = Create(*service, *receipt, "animation_clip", prefix + "Clip.alasset", {{"sprites", Value(sprites)}, {"fps", Value(3.0f)}});
            const Guid clip_guid = clip->GetGuid();
            Asset *alternate = Create(*service, *receipt, "animation_clip", prefix + "AlternateClip.alasset",
                                      {{"sprites", Value(sprites)}, {"fps", Value(4.0f)}});
            receipt->Check(alternate->GetGuid() != clip_guid, "BlendSpace replacement fixture uses a distinct actual Clip identity");
            const Value motion(Body{{"kind", Value("clip")}, {"asset", Value(clip_guid.ToString())}});
            Asset *controller = Create(*service, *receipt, "animation_controller", prefix + "Controller.alasset", {{"parameters", Value(Array{})},
                {"states", Value(Array{Value(Body{{"name", Value("GameplayIdle")}, {"motion", motion}})})},
                {"entry", Value("GameplayIdle")}, {"transitions", Value(Array{})}});
            Asset *blend = Create(*service, *receipt, "blend_space", prefix + "Blend.alasset", {{"dimensions", Value(1u)},
                {"x_range", Value(Array{Value(0.0f), Value(1.0f)})}, {"samples", Value(Array{
                    Value(Body{{"clip", Value(clip_guid.ToString())}, {"position", Value(Array{Value(0.0f), Value(0.0f)})}}),
                    Value(Body{{"clip", Value(clip_guid.ToString())}, {"position", Value(Array{Value(1.0f), Value(0.0f)})}})})}});
            CheckEditor<AnimationClipEditor>(*service, *receipt, *clip, *wrong_type, clip_guid, "clip");
            CheckEditor<AnimationControllerEditor>(*service, *receipt, *controller, *wrong_type, clip_guid, "controller");
            CheckEditor<BlendSpaceAssetEditor>(*service, *receipt, *blend, *wrong_type, alternate->GetGuid(), "blend");
            receipt->_phase = "complete";
            receipt->_result = "PASS";
            receipt->Write();
            return true;
        }
        catch (const std::exception &error)
        {
            if (receipt)
            {
                receipt->_result = "FAIL";
                receipt->_error = error.what();
                try { receipt->Write(); } catch (...) {}
            }
            return false;
        }
        catch (...)
        {
            if (receipt)
            {
                receipt->_result = "FAIL";
                receipt->_error = "non-standard exception";
                try { receipt->Write(); } catch (...) {}
            }
            return false;
        }
    }
}
#endif
