#include "VfxPreviewLifecycleSmoke.h"

#include "Automation/AutomationRegistry.h"
#include "Automation/AutomationTypes.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "Automation/EditorTestHarness.h"
#include "EditorApp.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Script/ScriptSystem.h"
#include "Project/ProjectManager.h"
#include "Render/Camera.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Scene/Scene.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxPreview.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>

namespace Ailu::Tests::VfxPreviewLifecycleSmoke
{
    using namespace Editor;

    namespace
    {
        namespace fs = std::filesystem;

        constexpr u32 kCaptureTimeoutFrames = 1200u;
        constexpr const char *kFixtureVfxUri = "project://Vfx/Fountain.alasset";
        constexpr const char *kFixtureSceneUri = "project://Scenes/VfxPipelineSmoke.almap";

        void Require(bool condition, StringView message)
        {
            if (!condition)
                throw std::runtime_error(String(message));
        }

        bool IsWithin(const fs::path &path, const fs::path &parent)
        {
            std::error_code error;
            const fs::path normalized_path = fs::weakly_canonical(path, error);
            if (error)
                return false;
            const fs::path normalized_parent = fs::weakly_canonical(parent, error);
            if (error)
                return false;
            auto path_it = normalized_path.begin();
            auto parent_it = normalized_parent.begin();
            for (; parent_it != normalized_parent.end(); ++parent_it, ++path_it)
                if (path_it == normalized_path.end() || *path_it != *parent_it)
                    return false;
            return true;
        }

        void CopyFixtureDirectory(const fs::path &source, const fs::path &destination)
        {
            Require(fs::is_directory(source), "lifecycle fixture source is not a directory");
            Require(!fs::exists(destination), "lifecycle fixture destination must be new");
            for (fs::recursive_directory_iterator iterator(source), end; iterator != end; ++iterator)
            {
                const fs::directory_entry &entry = *iterator;
                const fs::path relative_path = entry.path().lexically_relative(source);
                const String name = relative_path.generic_string();
                const bool skip = name == "Saved" || name.starts_with("Saved/") || name == "Build" || name.starts_with("Build/") ||
                                  name == "Intermediate" || name.starts_with("Intermediate/") || name == ".ailu" || name.starts_with(".ailu/") ||
                                  name.find("/ShaderDDC/") != String::npos;
                if (skip)
                {
                    if (entry.is_directory())
                        iterator.disable_recursion_pending();
                    continue;
                }
                Require(!entry.is_symlink(), "lifecycle fixture copy refuses symlinks");
                const fs::path destination_path = destination / relative_path;
                if (entry.is_directory())
                    fs::create_directories(destination_path);
                else if (entry.is_regular_file())
                {
                    fs::create_directories(destination_path.parent_path());
                    fs::copy_file(entry.path(), destination_path, fs::copy_options::overwrite_existing);
                }
            }
        }

        AutomationResult Invoke(EditorAutomationRegistry &registry, StringView method, AutomationObject arguments,
                                const AutomationPermissionSet &policy)
        {
            AutomationRequest request;
            request._method = method;
            request._arguments = std::move(arguments);
            request._context._caller = "VfxPreviewLifecycleSmoke";
            request._context._interactive = false;
            EditorAutomationContext context;
            context._request = &request._context;
            context._policy = &policy;
            context._registry = &registry;
            return registry.Invoke(method, context, request._arguments);
        }

        AutomationObject InvokeObject(EditorAutomationRegistry &registry, StringView method, AutomationObject arguments,
                                      const AutomationPermissionSet &policy)
        {
            AutomationResult result = Invoke(registry, method, std::move(arguments), policy);
            Require(result._success && result._data.IsObject(), result._success ? "automation result is not an object" : result._error._code + ": " + result._error._message);
            return result._data.AsObject();
        }

        String ReadString(const AutomationObject &object, const char *name)
        {
            const auto found = object.find(name);
            Require(found != object.end() && found->second.IsString(), std::format("automation result '{}' is missing", name));
            return found->second.AsString();
        }

        u64 ReadUInt(const AutomationObject &object, const char *name)
        {
            const auto found = object.find(name);
            Require(found != object.end() && found->second.IsInt(), std::format("automation result '{}' is missing", name));
            return found->second.AsUInt();
        }

        String ErrorCode(const AutomationResult &result)
        {
            return result._success ? String{} : result._error._code;
        }

        void RequireFailure(const AutomationResult &result, StringView expected_code, StringView operation)
        {
            Require(!result._success && result._error._code == expected_code,
                    std::format("{} expected '{}' failure, received {}", operation, expected_code, result._success ? "success" : result._error._code));
        }

        String CaptureState(const AutomationObject &capture)
        {
            return ReadString(capture, "state");
        }

        bool IsCaptureSubmittedAndPending(const AutomationObject &capture)
        {
            const auto submitted = capture.find("render_submitted");
            const auto readback = capture.find("readback_submitted");
            const auto image_state = capture.find("image_capture_state");
            const auto image_in_flight = capture.find("image_in_flight_count");
            const auto image_completed = capture.find("image_completed_frames");
            const auto image_requested = capture.find("image_requested_frames");
            const auto render_frame = capture.find("render_frame");
            return CaptureState(capture) == "capturing" && submitted != capture.end() && submitted->second.IsBool() &&
                   submitted->second.AsBool() && readback != capture.end() && readback->second.IsBool() && readback->second.AsBool() &&
                   image_state != capture.end() && image_state->second.IsString() &&
                   (image_state->second.AsString() == "capturing" || image_state->second.AsString() == "finalizing") &&
                   image_in_flight != capture.end() && image_in_flight->second.IsInt() && image_in_flight->second.AsUInt() > 0u &&
                   image_completed != capture.end() && image_completed->second.IsInt() && image_requested != capture.end() &&
                   image_requested->second.IsInt() && image_completed->second.AsUInt() < image_requested->second.AsUInt() &&
                   render_frame != capture.end() && render_frame->second.IsInt() && render_frame->second.AsUInt() > 0u;
        }

        Vector<u8> DecodeBase64(StringView input)
        {
            constexpr StringView kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            Vector<u8> output;
            u32 accumulator = 0u;
            u32 bits = 0u;
            for (const char character : input)
            {
                if (character == '=')
                    break;
                const size_t value = kAlphabet.find(character);
                Require(value != StringView::npos, "capture PNG base64 contains an invalid character");
                accumulator = (accumulator << 6u) | static_cast<u32>(value);
                bits += 6u;
                if (bits >= 8u)
                {
                    bits -= 8u;
                    output.push_back(static_cast<u8>((accumulator >> bits) & 0xffu));
                }
            }
            return output;
        }

        void WriteJson(const fs::path &path, const AutomationObject &object)
        {
            fs::create_directories(path.parent_path());
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            Require(static_cast<bool>(file), "could not create lifecycle smoke report");
            const String json = AutomationJson::Write(AutomationValue(object));
            file.write(json.data(), static_cast<std::streamsize>(json.size()));
            file.put('\n');
            Require(static_cast<bool>(file), "could not write lifecycle smoke report");
        }

        void WaitForGpuAndJobs()
        {
            Render::GraphicsContext::Get().WaitForGpu();
            JobSystem::Get().Wait();
            Render::GraphicsContext::Get().WaitForGpu();
            JobSystem::Get().Wait();
        }
    }

    struct ApplicationRun::Impl
    {
        enum class Phase
        {
            kAwaitCaptureA,
            kAwaitProjectShutdown,
            kAwaitCaptureB,
            kAwaitCloseCapture,
            kAwaitShutdownCapture,
            kAwaitClosedProjectShutdown,
            kDone,
            kFailed,
        };

        Editor::EditorApp &_app;
        fs::path _output_root;
        fs::path _project_a_root;
        fs::path _project_a_file;
        fs::path _project_b_root;
        fs::path _project_b_file;
        Delegate<>::Handle _after_update_handle = Delegate<>::kInvalidHandle;
        Delegate<>::Handle _before_update_handle = Delegate<>::kInvalidHandle;
        AutomationPermissionSet _policy = AutomationPermissionSet::All();
        AutomationObject _report;
        Guid _asset_guid;
        String _scene_uri = kFixtureSceneUri;
        u64 _session_a = 0u;
        u64 _capture_a = 0u;
        u64 _session_b = 0u;
        u64 _capture_b = 0u;
        u64 _session_close = 0u;
        u64 _capture_close = 0u;
        u64 _session_shutdown = 0u;
        u64 _capture_shutdown = 0u;
        u64 _capture_request_frame = 0u;
        u32 _capture_attempts = 0u;
        Phase _phase = Phase::kAwaitCaptureA;
        bool _passed = false;
        bool _finished = false;
        bool _pso_pending_materials_observed = false;
        String _failure;

        Impl(Editor::EditorApp &app, const fs::path &output_root) : _app(app), _output_root(fs::absolute(output_root).lexically_normal())
        {
            Require(_output_root.root_name() == fs::path(L"F:").root_name(), "VFX lifecycle artifacts must stay on the F: test volume");
            Require(ProjectManager::Get().HasOpenedProject(), "VFX lifecycle smoke requires an opened fixture project");
            Require(_app.GetGraphicsMode() == EApplicationGraphicsMode::kOffscreen, "VFX lifecycle smoke requires the offscreen Editor path");
            _app.SetMultiThreadRendering(true);
            fs::create_directories(_output_root);
            _project_a_file = ProjectManager::Get().CurrentProject().ProjectFilePath();
            _project_a_root = ProjectManager::Get().CurrentProject().RootDirectory();
            _project_b_root = _output_root / "project-b";
            CopyFixtureDirectory(_project_a_root, _project_b_root);
            _project_b_file = _project_b_root / fs::path(_project_a_file).filename();
            Require(fs::is_regular_file(_project_b_file), "second lifecycle fixture project file was not copied");

            ResourceMgr &resources = ResourceMgr::Get();
            Require(resources.HasMountedDomain(EAssetDomain::kEngine), "Engine resources are not mounted before project handoff");
            Require(resources.HasMountedDomain(EAssetDomain::kProject), "first project asset domain is not mounted");
            AssetOperationResult registered = resources.RegisterAssetDocument(kFixtureVfxUri, VfxAsset::StaticType());
            Require(registered._success && registered._asset != nullptr, "first project VFX fixture did not load");
            _asset_guid = registered._asset->GetGuid();

            {
                const Ref<VfxAsset> asset = resources.Load<VfxAsset>(_asset_guid);
                Require(asset != nullptr, "projection regression fixture asset did not load");
                const auto handle = resources.GetOrCreateAssetHandle<VfxAsset>(_asset_guid);
                VfxPreviewSettings settings;
                settings._width = settings._height = 256u;
                settings._camera_auto_fit = false;
                settings._camera_fov = 45.0f;
                String error;
                auto preview = VfxPreview::Create(_asset_guid, registered._asset->GetRevision(), asset, handle.GetRevision(), settings, error);
                Require(preview != nullptr, error.empty() ? "projection regression preview did not initialize" : error);
                const auto require_projection_aspect = [&preview](f32 expected_aspect)
                {
                    const auto &projection = preview->GetCamera()->GetProj();
                    Require(std::abs(projection[0][0] * expected_aspect - projection[1][1]) < 1.0e-5f,
                            "preview projection does not match its output aspect");
                };
                require_projection_aspect(1.0f);
                settings._width = 384u;
                Require(preview->SetCamera(settings, error), error.empty() ? "wide projection update failed" : error);
                require_projection_aspect(1.5f);
                settings._width = 128u;
                Require(preview->SetCamera(settings, error), error.empty() ? "portrait projection update failed" : error);
                require_projection_aspect(0.5f);
                preview->Close();
                _report.emplace("preview_projection_create_and_resize", AutomationValue(true));
            }

            auto *automation = _app.GetAutomationService();
            Require(automation != nullptr, "Editor Automation service is unavailable");
            EditorAutomationRegistry &registry = automation->Registry();
            Require(registry.Contains("vfx.preview") && registry.Contains("vfx.preview_status") &&
                        registry.Contains("vfx.capture") && registry.Contains("vfx.capture_status") &&
                        registry.Contains("vfx.capture_read") && registry.Contains("vfx.capture_cancel"),
                    "Editor Registry does not contain the production VFX preview/capture tools");

            const auto &engine_root = ResourceMgr::EngineResRootPath();
            _report.emplace("engine_resource_root_before", AutomationValue(PathUtils::ToUtf8(engine_root)));
            _report.emplace("project_a_root", AutomationValue(PathUtils::ToUtf8(_project_a_root)));
            _report.emplace("project_b_root", AutomationValue(PathUtils::ToUtf8(_project_b_root)));
            _report.emplace("asset_guid", AutomationValue(_asset_guid.ToString()));
            _report.emplace("registry_revision", AutomationValue(registry.Revision()));
            _report.emplace("multi_thread_rendering", AutomationValue(_app._is_multi_thread_rendering.load()));

            AutomationObject create_arguments{{"action", AutomationValue("create")},
                                              {"asset_guid", AutomationValue(_asset_guid.ToString())},
                                              {"seed", AutomationValue(57u)},
                                              {"resolution", AutomationValue(AutomationArray{AutomationValue(512), AutomationValue(512)})},
                                              {"fixed_step", AutomationValue(1.0 / 60.0)},
                                              {"camera", AutomationValue("auto_fit")},
                                              {"background", AutomationValue("dark")}};
            const AutomationObject created = InvokeObject(registry, "vfx.preview", std::move(create_arguments), _policy);
            _session_a = ReadUInt(created, "session_id");
            const AutomationPermissionSet safe_write = AutomationPermissionSet::With(EAutomationPermission::kSafeWrite);
            const AutomationPermissionSet external_effect = AutomationPermissionSet::With(EAutomationPermission::kExternalEffect);
            const AutomationObject capture_arguments{{"session_id", AutomationValue(_session_a)},
                                                      {"times", AutomationValue(AutomationArray{AutomationValue(29.0)})}};
            RequireFailure(Invoke(registry, "vfx.capture", capture_arguments, safe_write), AutomationErrors::kPermissionDenied,
                           "SafeWrite-only capture");
            RequireFailure(Invoke(registry, "vfx.capture", capture_arguments, external_effect), AutomationErrors::kPermissionDenied,
                           "ExternalEffect-only capture");
            const AutomationObject captured = InvokeObject(registry, "vfx.capture",
                capture_arguments, _policy);
            _capture_a = ReadUInt(captured, "capture_id");
            _capture_request_frame = _app.GetFrameCount();
            _report.emplace("project_a_preview", AutomationValue(created));
            _report.emplace("project_a_capture_queued", AutomationValue(captured));
            _report.emplace("project_a_active_scene_guid", AutomationValue(SceneManagement::SceneMgr::Get().ActiveScene()->AssetGuid().ToString()));
            _report.emplace("project_a_scene_edit_revision", AutomationValue(SceneManagement::SceneMgr::Get().ActiveScene()->EditRevision()));

            _after_update_handle = _app._after_update.Subscribe([this] { OnAfterUpdate(); });
            _before_update_handle = _app._before_update.Subscribe([this] { OnBeforeUpdate(); });
        }

        ~Impl()
        {
            if (_after_update_handle != Delegate<>::kInvalidHandle)
                _app._after_update.Unsubscribe(_after_update_handle);
            if (_before_update_handle != Delegate<>::kInvalidHandle)
                _app._before_update.Unsubscribe(_before_update_handle);
            if (!_finished && _phase != Phase::kDone)
            {
                try
                {
                    WaitForGpuAndJobs();
                }
                catch (...)
                {
                }
            }
        }

        EditorAutomationRegistry &Registry() const
        {
            return _app.GetAutomationService()->Registry();
        }

        AutomationResult Call(StringView method, AutomationObject arguments = {})
        {
            return Invoke(Registry(), method, std::move(arguments), _policy);
        }

        AutomationObject CallObject(StringView method, AutomationObject arguments = {})
        {
            return InvokeObject(Registry(), method, std::move(arguments), _policy);
        }

        void Record(String key, AutomationValue value)
        {
            _report.insert_or_assign(std::move(key), std::move(value));
        }

        void RecordCaptureStatus(String key, const AutomationObject &status)
        {
            Record(std::move(key), AutomationValue(status));
        }

        void ObservePendingMaterials()
        {
            u64 capture_id = 0u;
            switch (_phase)
            {
            case Phase::kAwaitCaptureA:
                capture_id = _capture_a;
                break;
            case Phase::kAwaitCaptureB:
                capture_id = _capture_b;
                break;
            case Phase::kAwaitCloseCapture:
                capture_id = _capture_close;
                break;
            case Phase::kAwaitShutdownCapture:
                capture_id = _capture_shutdown;
                break;
            default:
                return;
            }
            const AutomationResult result = Call("vfx.capture_status", {{"capture_id", AutomationValue(capture_id)}});
            if (!result._success || !result._data.IsObject())
                return;
            const AutomationObject &status = result._data.AsObject();
            const auto diagnostics = status.find("render_diagnostics");
            if (diagnostics == status.end() || !diagnostics->second.IsObject())
                return;
            const auto pending = diagnostics->second.AsObject().find("pending_materials");
            if (pending == diagnostics->second.AsObject().end() || !pending->second.IsInt() || pending->second.AsUInt() == 0u)
                return;
            if (_pso_pending_materials_observed)
                return;
            _pso_pending_materials_observed = true;
            RecordCaptureStatus("first_pso_pending_capture_status", status);
        }

        void CheckOldCaptureCancelled(u64 capture_id, u64 session_id, StringView suffix)
        {
            const AutomationObject status = CallObject("vfx.capture_status", {{"capture_id", AutomationValue(capture_id)}});
            Require(CaptureState(status) == "cancelled", "project-root service shutdown did not cancel the pending old capture");
            const AutomationResult old_preview = Call("vfx.preview_status", {{"session_id", AutomationValue(session_id)}});
            RequireFailure(old_preview, "preview_session_not_found", "old project preview session");
            const AutomationResult old_read = Call("vfx.capture_read", {{"capture_id", AutomationValue(capture_id)},
                                                                           {"frame_index", AutomationValue(0)}});
            RequireFailure(old_read, AutomationErrors::kCaptureNotReady, "old project capture read");
            Record(String("old_capture_after_") + String(suffix), AutomationValue(status));
            Record(String("old_session_error_after_") + String(suffix), AutomationValue(old_preview._error._code));
            Record(String("old_read_error_after_") + String(suffix), AutomationValue(old_read._error._code));
        }

        void WaitForGpuAndJobs()
        {
            Render::GraphicsContext::Get().WaitForGpu();
            JobSystem::Get().Wait();
            Render::GraphicsContext::Get().WaitForGpu();
            JobSystem::Get().Wait();
        }

        void MountProjectB()
        {
            ResourceMgr &resources = ResourceMgr::Get();
            Require(resources.HasMountedDomain(EAssetDomain::kEngine), "Engine asset mount disappeared during project switch");
            const Path engine_root_before = ResourceMgr::EngineResRootPath();
            const auto old_scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (old_scene != nullptr)
            {
                _report.emplace("project_a_scene_before_unload", AutomationValue(AutomationObject{
                    {"guid", AutomationValue(old_scene->AssetGuid().ToString())},
                    {"edit_revision", AutomationValue(old_scene->EditRevision())},
                    {"structure_revision", AutomationValue(old_scene->StructureRevision())}}));
            }

            SceneManagement::SceneShutdownContext scene_shutdown;
            scene_shutdown._scripts = ScriptSystem::TryGet();
            SceneManagement::SceneMgr::Get().ShutdownScenes(scene_shutdown);
            Render::Camera::sMain = nullptr;
            Render::Camera::sCurrent = nullptr;
            resources.Drain();
            resources.UnmountProject(_output_root / "cache-fallback");
            ResourceMgr::ConfigProject(&ProjectManager::Get().CurrentProject());
            ResourceMgrProjectMountConfig mount;
            const Project &project = ProjectManager::Get().CurrentProject();
            mount._project_root = project.RootDirectory();
            mount._project_asset_root = project.AssetDirectory();
            mount._project_library_root = project.LibraryDirectory();
            mount._project_database_path = Path(project.LibraryDirectory()) / "AssetDatabase.json";
            mount._cache_root = project.LibraryDirectory();
            mount._fallback_cache_root = _output_root / "cache-fallback";
            mount._read_only = project.IsReadOnly();
            Require(resources.MountProject(mount) == 0, "could not mount project B while retaining engine/editor resource domains");
            Require(ResourceMgr::EngineResRootPath() == engine_root_before && resources.HasMountedDomain(EAssetDomain::kEngine) &&
                        resources.HasMountedDomain(EAssetDomain::kProject),
                    "project switch changed the engine resource root or failed to restore project mounting");
            const auto opened_scene = SceneManagement::SceneMgr::Get().OpenScene(kFixtureSceneUri);
            Require(opened_scene != nullptr, "project B fixture scene did not reopen");
            SceneManagement::SceneMgr::Get().Tick(0.0f);
            Render::Camera *main_camera = opened_scene->FindMainCamera();
            Require(main_camera != nullptr, "project B fixture scene has no main camera");
            Render::Camera::sMain = main_camera;
            Render::Camera::sCurrent = main_camera;
            const AssetOperationResult loaded = resources.RegisterAssetDocument(kFixtureVfxUri, VfxAsset::StaticType());
            Require(loaded._success && loaded._asset != nullptr && loaded._asset->GetGuid() == _asset_guid,
                    "project B did not load its own copy of the same fixture VFX identity");
            Record("project_b_scene_guid", AutomationValue(opened_scene->AssetGuid().ToString()));
            Record("project_b_scene_edit_revision", AutomationValue(opened_scene->EditRevision()));
            Record("engine_resource_root_after", AutomationValue(PathUtils::ToUtf8(ResourceMgr::EngineResRootPath())));
            Record("project_b_mounted", AutomationValue(true));
        }

        u64 CreatePreview(u32 seed)
        {
            AutomationObject arguments{{"action", AutomationValue("create")},
                                        {"asset_guid", AutomationValue(_asset_guid.ToString())},
                                        {"seed", AutomationValue(seed)},
                                        {"resolution", AutomationValue(AutomationArray{AutomationValue(512), AutomationValue(512)})},
                                        {"fixed_step", AutomationValue(1.0 / 60.0)},
                                        {"camera", AutomationValue("auto_fit")},
                                        {"background", AutomationValue("dark")}};
            return ReadUInt(CallObject("vfx.preview", std::move(arguments)), "session_id");
        }

        u64 QueueCapture(u64 session_id, f64 sample_time)
        {
            const AutomationObject result = CallObject("vfx.capture", {{"session_id", AutomationValue(session_id)},
                                                                       {"times", AutomationValue(AutomationArray{AutomationValue(sample_time)})}});
            _capture_request_frame = _app.GetFrameCount();
            return ReadUInt(result, "capture_id");
        }

        void RequireSubmittedPending(const AutomationObject &capture, StringView label)
        {
            Require(IsCaptureSubmittedAndPending(capture),
                    std::format("{} did not reach a real submitted pending GPU readback: {}", label, AutomationJson::Write(AutomationValue(capture))));
            Require(_app.GetFrameCount() > _capture_request_frame, "capture did not cross an Editor EndFrame before handoff");
            RecordCaptureStatus(String(label) + "_pending_status", capture);
        }

        void SwitchToProjectB()
        {
            ProjectManager::Get().CloseProject();
            Require(ProjectManager::Get().OpenProject(_project_b_file.wstring()), "ProjectManager could not reopen the second private fixture");
            Record("project_close_reopen", AutomationValue(AutomationObject{
                {"closed_project_a", AutomationValue(true)},
                {"opened_project_b", AutomationValue(true)},
                {"active_root", AutomationValue(PathUtils::ToUtf8(ProjectManager::Get().CurrentProject().RootDirectory()))}}));
            _phase = Phase::kAwaitProjectShutdown;
        }

        void StartCaptureB()
        {
            Require(ProjectManager::Get().HasOpenedProject() &&
                        PathUtils::ToUtf8(ProjectManager::Get().CurrentProject().RootDirectory()) == PathUtils::ToUtf8(_project_b_root),
                    "new project B is not active before creating the replacement preview");
            _session_b = CreatePreview(71u);
            _capture_b = QueueCapture(_session_b, 0.25);
            Record("project_b_preview_session_id", AutomationValue(_session_b));
            Record("project_b_capture_id", AutomationValue(_capture_b));
            _phase = Phase::kAwaitCaptureB;
        }

        void ReadAndValidateCaptureB(const AutomationObject &status)
        {
            Require(CaptureState(status) == "completed", "replacement project capture did not complete");
            const AutomationObject read = CallObject("vfx.capture_read", {{"capture_id", AutomationValue(_capture_b)},
                                                                           {"frame_index", AutomationValue(0)}});
            Require(ReadUInt(read, "capture_id") == _capture_b && ReadUInt(read, "session_id") == _session_b,
                    "replacement capture returned a frame owned by another project/session");
            Require(ReadString(read, "asset_guid") == _asset_guid.ToString(), "replacement capture asset GUID does not match the B fixture");
            Require(ReadString(read, "mime_type") == "image/png", "replacement capture did not return PNG data");
            const Vector<u8> png = DecodeBase64(ReadString(read, "image_base64"));
            constexpr std::array<u8, 8> kPngSignature{137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
            Require(png.size() > kPngSignature.size() && std::equal(kPngSignature.begin(), kPngSignature.end(), png.begin()),
                    "replacement capture returned invalid PNG bytes");
            const fs::path png_path = _output_root / "project-b-frame.png";
            std::ofstream image_file(png_path, std::ios::binary | std::ios::trunc);
            image_file.write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
            Require(static_cast<bool>(image_file), "could not save the project B capture evidence");
            const fs::path job_path = _project_b_root / L"Saved" / L"Automation" / L"VfxPreview" /
                                      std::format(L"capture_{}", _capture_b);
            Require(fs::is_directory(job_path), "project B capture artifact directory was not used");
            Record("project_b_capture_status", AutomationValue(status));
            Record("project_b_capture_read", AutomationValue(read));
            Record("project_b_png", AutomationValue(PathUtils::ToUtf8(png_path)));
            _passed = true;
            _session_close = CreatePreview(73u);
            _capture_close = QueueCapture(_session_close, 10.0);
            _phase = Phase::kAwaitCloseCapture;
        }

        void ClosePendingSession(const AutomationObject &status)
        {
            RequireSubmittedPending(status, "project B close");
            const AutomationResult close = Call("vfx.preview", {{"action", AutomationValue("close")},
                                                                  {"session_id", AutomationValue(_session_close)}});
            Require(close._success, "closing a preview during real GPU readback failed");
            const AutomationObject cancelled = CallObject("vfx.capture_status", {{"capture_id", AutomationValue(_capture_close)}});
            Require(CaptureState(cancelled) == "cancelled", "closing a preview did not cancel its pending capture");
            const AutomationResult read = Call("vfx.capture_read", {{"capture_id", AutomationValue(_capture_close)},
                                                                      {"frame_index", AutomationValue(0)}});
            RequireFailure(read, AutomationErrors::kCaptureNotReady, "closed preview pending capture read");
            Record("closed_pending_capture", AutomationValue(cancelled));
            Record("closed_pending_session_id", AutomationValue(_session_close));
            Record("closed_pending_read_error", AutomationValue(read._error._code));
            WaitForGpuAndJobs();
            _session_shutdown = CreatePreview(79u);
            _capture_shutdown = QueueCapture(_session_shutdown, 29.0);
            _phase = Phase::kAwaitShutdownCapture;
        }

        void ShutdownPendingCapture(const AutomationObject &status)
        {
            RequireSubmittedPending(status, "project B service shutdown");
            ProjectManager::Get().CloseProject();
            Record("project_b_closed_with_pending_capture", AutomationValue(true));
            _phase = Phase::kAwaitClosedProjectShutdown;
        }

        void CompleteClosedProjectShutdown()
        {
            const AutomationObject cancelled = CallObject("vfx.capture_status", {{"capture_id", AutomationValue(_capture_shutdown)}});
            Require(CaptureState(cancelled) == "cancelled", "project close did not shut down the pending preview capture");
            const AutomationResult old_preview = Call("vfx.preview_status", {{"session_id", AutomationValue(_session_shutdown)}});
            RequireFailure(old_preview, "preview_session_not_found", "preview after project close shutdown");
            const AutomationResult old_read = Call("vfx.capture_read", {{"capture_id", AutomationValue(_capture_shutdown)},
                                                                         {"frame_index", AutomationValue(0)}});
            RequireFailure(old_read, AutomationErrors::kCaptureNotReady, "capture after project close shutdown");
            Record("shutdown_pending_capture", AutomationValue(cancelled));
            Record("shutdown_old_session_error", AutomationValue(old_preview._error._code));
            Record("shutdown_old_capture_read_error", AutomationValue(old_read._error._code));

            WaitForGpuAndJobs();
            SceneManagement::SceneShutdownContext scene_shutdown;
            scene_shutdown._scripts = ScriptSystem::TryGet();
            SceneManagement::SceneMgr::Get().ShutdownScenes(scene_shutdown);
            ResourceMgr::Get().Drain();
            ResourceMgr::Get().UnmountProject(_output_root / "cache-fallback");
            Require(ProjectManager::Get().OpenProject(_project_b_file.wstring()), "could not leave Editor on the final private project after close smoke");
            ResourceMgr::ConfigProject(&ProjectManager::Get().CurrentProject());
            ResourceMgrProjectMountConfig mount;
            const Project &project = ProjectManager::Get().CurrentProject();
            mount._project_root = project.RootDirectory();
            mount._project_asset_root = project.AssetDirectory();
            mount._project_library_root = project.LibraryDirectory();
            mount._project_database_path = Path(project.LibraryDirectory()) / "AssetDatabase.json";
            mount._cache_root = project.LibraryDirectory();
            mount._fallback_cache_root = _output_root / "cache-fallback";
            mount._read_only = project.IsReadOnly();
            Require(ResourceMgr::Get().MountProject(mount) == 0, "could not restore project B after final root-close probe");
            Require(SceneManagement::SceneMgr::Get().OpenScene(kFixtureSceneUri) != nullptr,
                    "could not restore a private project scene after the shutdown probe");
            SceneManagement::SceneMgr::Get().Tick(0.0f);
            Record("post_shutdown_project_restored", AutomationValue(true));
            _finished = true;
            _phase = Phase::kDone;
            _app.RequestExit();
        }

        void OnAfterUpdate()
        {
            try
            {
                if (_phase == Phase::kAwaitCaptureA)
                {
                    const AutomationObject status = CallObject("vfx.capture_status", {{"capture_id", AutomationValue(_capture_a)}});
                    if (CaptureState(status) == "completed")
                        throw std::runtime_error("project A capture completed before the root-switch pending-readback gate was observable");
                    if (IsCaptureSubmittedAndPending(status) && _app.GetFrameCount() > _capture_request_frame)
                    {
                        RequireSubmittedPending(status, "project A root change");
                        Record("project_a_capture_id", AutomationValue(_capture_a));
                        SwitchToProjectB();
                    }
                    else if (_app.GetFrameCount() - _capture_request_frame > kCaptureTimeoutFrames)
                        throw std::runtime_error("project A capture never reached a real submitted pending readback");
                }
                else if (_phase == Phase::kAwaitCaptureB)
                {
                    const AutomationObject status = CallObject("vfx.capture_status", {{"capture_id", AutomationValue(_capture_b)}});
                    if (CaptureState(status) == "completed")
                        ReadAndValidateCaptureB(status);
                    else if (_app.GetFrameCount() - _capture_request_frame > kCaptureTimeoutFrames)
                        throw std::runtime_error("project B replacement session capture timed out");
                }
                else if (_phase == Phase::kAwaitCloseCapture)
                {
                    const AutomationObject status = CallObject("vfx.capture_status", {{"capture_id", AutomationValue(_capture_close)}});
                    if (IsCaptureSubmittedAndPending(status))
                        ClosePendingSession(status);
                    else if (CaptureState(status) == "completed")
                        throw std::runtime_error("project B close capture completed before the pending-close gate");
                    else if (_app.GetFrameCount() - _capture_request_frame > kCaptureTimeoutFrames)
                        throw std::runtime_error("project B close capture never reached a pending readback");
                }
                else if (_phase == Phase::kAwaitShutdownCapture)
                {
                    const AutomationObject status = CallObject("vfx.capture_status", {{"capture_id", AutomationValue(_capture_shutdown)}});
                    if (IsCaptureSubmittedAndPending(status))
                        ShutdownPendingCapture(status);
                    else if (CaptureState(status) == "completed")
                        throw std::runtime_error("project B shutdown capture completed before the pending-shutdown gate");
                    else if (_app.GetFrameCount() - _capture_request_frame > kCaptureTimeoutFrames)
                        throw std::runtime_error("project B shutdown capture never reached a pending readback");
                }
            }
            catch (const std::exception &exception)
            {
                Fail(exception.what());
            }
        }

        void OnBeforeUpdate()
        {
            ObservePendingMaterials();
            if (_phase != Phase::kAwaitProjectShutdown)
            {
                if (_phase == Phase::kAwaitClosedProjectShutdown)
                {
                    try
                    {
                        CompleteClosedProjectShutdown();
                    }
                    catch (const std::exception &exception)
                    {
                        Fail(exception.what());
                    }
                }
                return;
            }
            try
            {
                CheckOldCaptureCancelled(_capture_a, _session_a, "project_close_reopen");
                WaitForGpuAndJobs();
                MountProjectB();
                const auto second_preview = CallObject("vfx.preview", {{"action", AutomationValue("create")},
                                                                        {"asset_guid", AutomationValue(_asset_guid.ToString())},
                                                                        {"seed", AutomationValue(71u)},
                                                                        {"resolution", AutomationValue(AutomationArray{AutomationValue(512), AutomationValue(512)})},
                                                                        {"fixed_step", AutomationValue(1.0 / 60.0)},
                                                                        {"camera", AutomationValue("auto_fit")},
                                                                        {"background", AutomationValue("dark")}});
                _session_b = ReadUInt(second_preview, "session_id");
                _capture_b = QueueCapture(_session_b, 0.25);
                Record("project_b_preview", AutomationValue(second_preview));
                Record("project_b_capture_queued", AutomationValue(AutomationObject{{"capture_id", AutomationValue(_capture_b)},
                                                                                  {"session_id", AutomationValue(_session_b)}}));
                _phase = Phase::kAwaitCaptureB;
            }
            catch (const std::exception &exception)
            {
                Fail(exception.what());
            }
        }

        void Fail(StringView message)
        {
            _failure = String(message);
            Record("error", AutomationValue(_failure));
            _phase = Phase::kFailed;
            try
            {
                WaitForGpuAndJobs();
                if (ResourceMgr::TryGet() != nullptr && ResourceMgr::Get().HasMountedDomain(EAssetDomain::kProject))
                    ResourceMgr::Get().UnmountProject(_output_root / "cache-fallback");
                if (!ProjectManager::Get().HasOpenedProject())
                {
                    Require(ProjectManager::Get().OpenProject(_project_b_file.wstring()), "failed to restore a private project after lifecycle failure");
                    ResourceMgr::ConfigProject(&ProjectManager::Get().CurrentProject());
                    ResourceMgrProjectMountConfig mount;
                    const Project &project = ProjectManager::Get().CurrentProject();
                    mount._project_root = project.RootDirectory();
                    mount._project_asset_root = project.AssetDirectory();
                    mount._project_library_root = project.LibraryDirectory();
                    mount._project_database_path = Path(project.LibraryDirectory()) / "AssetDatabase.json";
                    mount._cache_root = project.LibraryDirectory();
                    mount._fallback_cache_root = _output_root / "cache-fallback";
                    mount._read_only = project.IsReadOnly();
                    ResourceMgr::Get().MountProject(mount);
                    SceneManagement::SceneMgr::Get().OpenScene(kFixtureSceneUri);
                }
            }
            catch (...)
            {
            }
            _app.RequestExit();
        }

        bool Finish()
        {
            if (_after_update_handle != Delegate<>::kInvalidHandle)
            {
                _app._after_update.Unsubscribe(_after_update_handle);
                _after_update_handle = Delegate<>::kInvalidHandle;
            }
            if (_before_update_handle != Delegate<>::kInvalidHandle)
            {
                _app._before_update.Unsubscribe(_before_update_handle);
                _before_update_handle = Delegate<>::kInvalidHandle;
            }
            _passed = _passed && _phase == Phase::kDone && _failure.empty();
            Record("status", AutomationValue(_passed ? "PASS" : "FAIL"));
            Record("pso_pending_materials_observed", AutomationValue(_pso_pending_materials_observed));
            Record("completed_frame", AutomationValue(_app.GetFrameCount()));
            WriteJson(_output_root / "vfx-preview-lifecycle.json", _report);
            _finished = true;
            return _passed;
        }
    };

    ApplicationRun::ApplicationRun(Editor::EditorApp &app, const std::filesystem::path &output_root)
        : _impl(std::make_unique<Impl>(app, output_root))
    {
    }

    ApplicationRun::~ApplicationRun() = default;

    void ApplicationRun::FinishCapture()
    {
        if (_impl != nullptr)
        {
            _impl->Finish();
        }
    }

    bool ApplicationRun::FinishShutdown()
    {
        return _impl == nullptr || _impl->Finish();
    }
} // namespace Ailu::Tests::VfxPreviewLifecycleSmoke
