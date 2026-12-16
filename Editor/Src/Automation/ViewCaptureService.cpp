#include "Framework/Common/StringUtils.h"
#include "Framework/Common/StringConversion.h"
#include "Automation/ViewCaptureService.h"
#include "Automation/AutomationJson.h"

#include "EditorApp.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Project/ProjectManager.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderPipeline.h"
#include "Scene/Components/CameraComponents.h"
#include "Framework/Math/Guid.h"
#include "Scene/Scene.h"
#include "UI/WidgetObservation.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <fstream>
#include <set>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            constexpr u64 kDefaultReadMaxBytes = 8ull * 1024ull * 1024ull;
            constexpr u64 kHardReadMaxBytes = 8ull * 1024ull * 1024ull;
            constexpr u64 kCaptureTimeoutFrames = 300u;
            constexpr size_t kMaxRetainedJobs = 8u;
            constexpr u32 kMinDimension = 8u;
            constexpr u32 kMaxDimension = 4095u;

            String EncodeBase64(const Vector<u8> &data)
            {
                static constexpr char kAlphabet[] =
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                String result;
                result.reserve(((data.size() + 2u) / 3u) * 4u);
                for (size_t index = 0u; index < data.size(); index += 3u)
                {
                    const u32 first = data[index];
                    const u32 second = index + 1u < data.size() ? data[index + 1u] : 0u;
                    const u32 third = index + 2u < data.size() ? data[index + 2u] : 0u;
                    const u32 value = (first << 16u) | (second << 8u) | third;
                    result += kAlphabet[(value >> 18u) & 0x3Fu];
                    result += kAlphabet[(value >> 12u) & 0x3Fu];
                    result += index + 1u < data.size() ? kAlphabet[(value >> 6u) & 0x3Fu] : '=';
                    result += index + 2u < data.size() ? kAlphabet[value & 0x3Fu] : '=';
                }
                return result;
            }

            bool ReadFileBytes(const std::filesystem::path &path, Vector<u8> &out, String &error)
            {
                std::ifstream file(path, std::ios::binary);
                if (!file)
                {
                    error = "failed to open capture file";
                    return false;
                }
                file.seekg(0, std::ios::end);
                const std::streamoff size = file.tellg();
                if (size < 0)
                {
                    error = "failed to size capture file";
                    return false;
                }
                file.seekg(0, std::ios::beg);
                out.resize(static_cast<size_t>(size));
                if (!out.empty() && !file.read(reinterpret_cast<char *>(out.data()), size))
                {
                    error = "failed to read capture file";
                    return false;
                }
                return true;
            }

            bool IsPng(const std::filesystem::path &path)
            {
                const String extension = StringUtils::ToLowerAscii(path.extension().string());
                return extension == ".png";
            }
        }// namespace

        const char *ViewCaptureService::StateToString(EState state)
        {
            switch (state)
            {
                case EState::kWaitingForRender: return "waiting_render";
                case EState::kWaitingCapture: return "waiting_capture";
                case EState::kCapturing: return "capturing";
                case EState::kCompleted: return "completed";
                case EState::kFailed: return "failed";
                case EState::kCancelled: return "cancelled";
            }
            return "failed";
        }

        const char *ViewCaptureService::ViewKindToString(EViewKind kind)
        {
            switch (kind)
            {
                case EViewKind::kScene: return "scene";
                case EViewKind::kGame: return "game";
                case EViewKind::kCamera: return "camera";
            }
            return "game";
        }

        bool ViewCaptureService::ParseViewKind(StringView text, EViewKind &out)
        {
            if (text == "scene")
                out = EViewKind::kScene;
            else if (text == "game")
                out = EViewKind::kGame;
            else if (text == "camera")
                out = EViewKind::kCamera;
            else
                return false;
            return true;
        }

        bool ViewCaptureService::ResolveCamera(const Job &job, Render::Camera *&camera,
                                               AutomationError &error) const
        {
            SceneManagement::Scene *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
            {
                error = AutomationError::Make(AutomationErrors::kSceneNotOpen, "no scene is open");
                return false;
            }
            camera = nullptr;
            switch (job._view_kind)
            {
                case EViewKind::kScene:
                    camera = EditorApp::GetEditor() != nullptr ? EditorApp::GetEditor()->GetSceneCamera() : nullptr;
                    break;
                case EViewKind::kGame:
                    camera = scene->FindMainCamera();
                    break;
                case EViewKind::kCamera:
                {
                    const Guid guid(job._camera_guid);
                    if (!guid.IsValid())
                    {
                        error = AutomationError::Make(AutomationErrors::kInvalidGuid, "camera_guid is invalid");
                        return false;
                    }
                    const ECS::Entity entity = scene->FindEntity(guid);
                    if (entity == ECS::kInvalidEntity)
                    {
                        error = AutomationError::Make(AutomationErrors::kEntityNotFound, "camera entity not found");
                        return false;
                    }
                    ECS::CCamera *component = scene->GetRegister().GetComponent<ECS::CCamera>(entity);
                    if (component == nullptr)
                    {
                        error = AutomationError::Make(AutomationErrors::kComponentNotFound,
                                                      "entity has no camera component");
                        return false;
                    }
                    if (!scene->IsEntityEnabled(entity) ||
                        !scene->GetRegister().IsComponentEnabled<ECS::CCamera>(entity))
                    {
                        error = AutomationError::Make(AutomationErrors::kTargetNotFound,
                                                      "camera entity is disabled");
                        return false;
                    }
                    camera = &component->_camera;
                    break;
                }
            }
            if (camera == nullptr)
            {
                error = AutomationError::Make(AutomationErrors::kTargetNotFound, "requested view camera is unavailable");
                return false;
            }
            return true;
        }

        ViewCaptureService::~ViewCaptureService()
        {
            Shutdown();
        }

        AutomationResult ViewCaptureService::Request(const RequestOptions &options)
        {
            if (_active_id != 0u)
            {
                const auto active = _jobs.find(_active_id);
                if (active != _jobs.end() && active->second._state != EState::kCompleted &&
                    active->second._state != EState::kFailed && active->second._state != EState::kCancelled)
                {
                    AutomationError error = AutomationError::Make(AutomationErrors::kCaptureBusy,
                                                                  "another view capture is still active");
                    error._details.emplace("capture_id", AutomationValue(_active_id));
                    return AutomationResult::Fail(std::move(error));
                }
                _active_id = 0u;
            }

            if (options._include_ui_metadata)
            {
                if (options._view_kind != EViewKind::kGame || options._widget_handles.empty() || options._widget_handles.size() > 128u ||
                    !options._ui_source_valid)
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  "UI capture requires game view, 1..128 explicit full widget handles and a trusted run validator");
                }
                std::set<std::pair<u32, u32>> handles;
                for (const auto &handle: options._widget_handles)
                {
                    if (!handle.IsValid() || handle._generation == 0u || !handles.emplace(handle._index, handle._generation).second)
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "UI capture widget handles must be valid and unique");
                    }
                }
            }
            Job job;
            job._id = _next_id++;
            job._view_kind = options._view_kind;
            job._camera_guid = options._camera_guid;
            job._requested_width = options._width;
            job._requested_height = options._height;
            job._run_id = options._run_id;
            job._run_instance = options._run_instance;
            job._gameplay_step = options._gameplay_step;
            job._request_frame = Application::Get().GetFrameCount();

            SceneManagement::Scene *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "no scene is open");
            job._scene_guid = scene->AssetGuid().ToString();
            job._scene_revision = scene->EditRevision();
            job._include_ui_metadata = options._include_ui_metadata;
            if (job._include_ui_metadata)
            {
                job._widget_handles = options._widget_handles;
                job._ui_source_valid = options._ui_source_valid;
                job._ui_scene_lifetime = scene->LifetimeReference();
                job._ui_scene_id = scene->ID();
                job._ui_metadata = {{"available", AutomationValue(false)}, {"reason", AutomationValue("waiting_render")}};
                if (!IsUISourceCurrent(job))
                {
                    return AutomationResult::Fail(AutomationErrors::kCaptureNotReady, "UI capture run, step or Scene is stale");
                }
            }

            Render::Camera *camera = nullptr;
            AutomationError resolve_error;
            if (!ResolveCamera(job, camera, resolve_error))
                return AutomationResult::Fail(std::move(resolve_error));
            job._camera_name = camera->Name();

            const auto current_size = camera->OutputSize();
            job._camera_position = camera->Position();
            job._camera_forward = camera->Forward();
            job._camera_orthographic = camera->Type() == Render::ECameraType::kOrthographic;
            job._camera_size = camera->Size();
            job._camera_near = camera->Near();
            job._camera_far = camera->Far();
            const auto resolve_dimension = [](u32 requested, u32 fallback) -> u32
            {
                const u32 value = requested == 0u ? fallback : requested;
                return std::clamp(value, kMinDimension, kMaxDimension);
            };
            job._width = resolve_dimension(job._requested_width, current_size.x != 0u ? current_size.x : 1280u);
            job._height = resolve_dimension(job._requested_height, current_size.y != 0u ? current_size.y : 720u);

            _jobs.emplace(job._id, job);
            _active_id = job._id;
            LOG_INFO("[Automation] view capture queued: id={} view={} camera='{}' {}x{}", job._id,
                     ViewKindToString(job._view_kind), job._camera_name, job._width, job._height);
            return AutomationResult::Ok(BuildStatus(_jobs.at(job._id)));
        }

        void ViewCaptureService::BeforeRender()
        {
            if (_active_id == 0u)
                return;
            const auto found = _jobs.find(_active_id);
            if (found == _jobs.end() || found->second._state != EState::kWaitingForRender)
                return;
            Job &job = found->second;
            if (job._include_ui_metadata && !IsUISourceCurrent(job))
            {
                FailJob(job, AutomationErrors::kCaptureNotReady, "UI capture run, step or Scene is stale");
                return;
            }
            Render::Camera *camera = nullptr;
            AutomationError error;
            if (!ResolveCamera(job, camera, error))
            {
                FailJob(job, error._code, error._message);
                return;
            }

            job._previous_camera = Render::Camera::sCurrent;
            job._selected_camera = camera;
            if (job._include_ui_metadata)
            {
                job._ui_previous_camera_id = job._previous_camera != nullptr ? job._previous_camera->ID() : kInvalidObjectId;
                job._ui_selected_camera_id = camera->ID();
            }
            const auto previous_size = camera->OutputSize();
            job._previous_width = previous_size.x;
            job._previous_height = previous_size.y;
            camera->OutputSize(static_cast<u16>(job._width), static_cast<u16>(job._height));
            Render::Camera::sCurrent = camera;
            job._camera_applied = true;
            job._render_frame = Application::Get().GetFrameCount();
            job._state = EState::kWaitingCapture;
        }

        bool ViewCaptureService::IsUISourceCurrent(const Job &job) const
        {
            const auto lifetime = job._ui_scene_lifetime.lock();
            const auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
            return Application::Instance() != nullptr && Application::IsMainThread() && scene != nullptr &&
                   SceneManagement::SceneMgr::Get().ActiveScene() == scene && scene->ID() == job._ui_scene_id &&
                   scene->AssetGuid().ToString() == job._scene_guid && job._ui_source_valid && job._ui_source_valid();
        }

        void ViewCaptureService::AfterRender()
        {
            const auto found = _jobs.find(_active_id);
            if (found == _jobs.end() || found->second._state != EState::kWaitingCapture)
            {
                return;
            }
            Job &job = found->second;
            if (Render::g_pGfxContext == nullptr || !Render::GraphicsContext::Get().HasProducingFrame())
                return;
            // Tick reads this target before the next admission; retain the ID of the frame that actually produced it.
            job._source_submission_frame = Render::GraphicsContext::Get().GetProducingFrameId();
            if (!job._include_ui_metadata)
                return;
            if (!IsUISourceCurrent(job))
            {
                FailJob(job, AutomationErrors::kCaptureNotReady, "UI capture run, step or Scene is stale");
                return;
            }
            auto *ui = UI::GameUIService::Get();
            auto *pipeline = Render::RenderPipeline::Instance();
            auto *scene_target = pipeline != nullptr ? pipeline->GetTarget(0) : nullptr;
            auto *target = pipeline != nullptr ? pipeline->GetGameViewOutput() : nullptr;
            auto *camera = dynamic_cast<Render::Camera *>(ObjectRegister::Get().Find(job._ui_selected_camera_id));
            // These are the actual just-returned RenderPipeline::Render GameUIComposite predicates, not cached-target presence alone.
            if (Application::Get().IsOffscreen() || ui == nullptr || !ui->HasWidgets() || scene_target == nullptr || target == nullptr || camera == nullptr ||
                Render::Camera::sCurrent != camera || ui->ViewContext()._output != target || target->Width() != scene_target->Width() ||
                target->Height() != scene_target->Height() || target->Width() != job._width || target->Height() != job._height)
            {
                FailJob(job, AutomationErrors::kCaptureNotReady, "Current frame has no verified GameView UI composite");
                return;
            }
            UI::GameUIObservationRequest request;
            request._scene = SceneManagement::SceneMgr::Get().ActiveScene();
            request._widget_handles = job._widget_handles;
            request._has_widget_whitelist = true;
            request._max_widgets = static_cast<u32>(job._widget_handles.size());
            request._max_elements = 1024u;
            const auto observation = ui->Inspect(request);
            if (!observation._available)
            {
                if (observation._reason == "not_ready")
                {
                    job._ui_metadata["reason"] = AutomationValue("layout_not_ready");
                    return;// The normal next frame may complete layout; never advance UI or Scene here.
                }
                FailJob(job, AutomationErrors::kCaptureNotReady, "UI capture observation is stale: " + observation._reason);
                return;
            }
            if (observation._truncated || observation._widgets.size() != job._widget_handles.size())
            {
                FailJob(job, AutomationErrors::kCaptureNotReady, "UI capture requires complete selected widget observations");
                return;
            }
            const u64 application_frame = Application::Get().GetFrameCount();
            AutomationArray widgets;
            for (const auto &widget: observation._widgets)
            {
                const auto &layout = widget._tree._layout;
                if (!layout._ready || !layout._has_frame_index)
                {
                    job._ui_metadata["reason"] = AutomationValue("layout_not_ready");
                    return;
                }
                if (!widget._has_origin_revision || widget._asset_guid.IsEmpty() || layout._frame_index > application_frame || widget._tree._truncated)
                {
                    FailJob(job, AutomationErrors::kCaptureNotReady, "UI capture lacks an exact source asset or completed layout identity");
                    return;
                }
                widgets.emplace_back(
                        AutomationObject{{"widget_handle", AutomationValue(AutomationObject{{"index", AutomationValue(widget._handle._index)},
                                                                                            {"generation", AutomationValue(widget._handle._generation)}})},
                                         {"asset_guid", AutomationValue(widget._asset_guid.ToString())},
                                         {"origin_asset_revision", AutomationValue(widget._origin_asset_revision)},
                                         {"origin_snapshot_revision", AutomationValue(widget._origin_snapshot_revision)},
                                         {"layout_revision", AutomationValue(layout._revision)},
                                         {"layout_frame_index", AutomationValue(layout._frame_index)},
                                         {"layout_ready", AutomationValue(true)},
                                         {"visible", AutomationValue(widget._visible)}});
            }
            job._ui_capture_target = std::dynamic_pointer_cast<Render::RenderTexture>(target->SharedFromThis());
            if (job._ui_capture_target == nullptr || Render::g_pGfxContext == nullptr)
            {
                FailJob(job, AutomationErrors::kCaptureNotReady, "UI capture target ownership or graphics context is unavailable");
                return;
            }
            job._render_frame = application_frame;
            job._scene_revision = request._scene->EditRevision();
            job._camera_name = camera->Name();
            job._camera_position = camera->Position();
            job._camera_forward = camera->Forward();
            job._camera_orthographic = camera->Type() == Render::ECameraType::kOrthographic;
            job._camera_size = camera->Size();
            job._camera_near = camera->Near();
            job._camera_far = camera->Far();
            job._ui_source_graphics_frame = job._source_submission_frame;
            job._ui_metadata = {{"available", AutomationValue(false)},
                                {"reason", AutomationValue("waiting_readback")},
                                {"source_application_frame", AutomationValue(application_frame)},
                                {"source_graphics_frame", AutomationValue(job._ui_source_graphics_frame)},
                                {"widgets", AutomationValue(std::move(widgets))}};
            // No callbacks, UI mutation or Present occurs between this value sample and the ordered readback command.
            BeginCapture(job);
        }

        void ViewCaptureService::BeginCapture(Job &job)
        {
            if (Render::g_pGfxContext == nullptr)
            {
                FailJob(job, AutomationErrors::kEditorNotReady, "graphics context is unavailable");
                return;
            }
            Render::RenderPipeline *pipeline = Render::RenderPipeline::Instance();
            // The game view must capture the HUD-composited surface that GameView actually displays.
            Render::RenderTexture *target =
                    job._include_ui_metadata
                            ? job._ui_capture_target.get()
                            : (pipeline != nullptr ? (job._view_kind == EViewKind::kGame ? pipeline->GetGameViewTarget() : pipeline->GetTarget(0)) : nullptr);
            if (target == nullptr || target->Width() == 0u || target->Height() == 0u)
            {
                FailJob(job, AutomationErrors::kEditorNotReady, "view render target is unavailable");
                return;
            }

            if (!ProjectManager::Get().HasOpenedProject())
            {
                FailJob(job, AutomationErrors::kProjectNotOpen, "a project must be open for view capture");
                return;
            }
            std::filesystem::path root = ProjectManager::Get().CurrentProject().RootDirectory();
            root /= "Saved";
            root /= "Automation";
            root /= "ViewCapture";
            std::error_code filesystem_error;
            std::filesystem::create_directories(root, filesystem_error);
            if (filesystem_error)
            {
                FailJob(job, AutomationErrors::kCommandFailed,
                        std::format("failed to create capture directory: {}", filesystem_error.message()));
                return;
            }

            Render::ImageCaptureSequenceDesc desc;
            desc._frame_count = 1u;
            desc._frame_interval = 1u;
            desc._output_format = Render::EImageCaptureOutputFormat::kPng;
            desc._output_directory = root.wstring();
            desc._file_prefix = std::format("view_{}", job._id);
            desc._write_manifest = job._include_ui_metadata;
            // Capture the displayed camera output. Renderer presentation is display-linear; HUD output is already sRGB encoded.
            desc._tone_map_hdr = false;

            Render::ImageCaptureTextureDesc source;
            source._debug_name = "AutomationViewCapture";
            source._has_explicit_restore_state = true;
            // Renderer presentation and HUD output stages publish shader-readable textures.
            source._restore_state = Render::EResourceState::kAllShaderResource;

            auto command_buffer = Render::CommandBufferPool::Get("AutomationViewCapture");
            job._session_id = Render::ImageCaptureService::CaptureOnce(*command_buffer, target, source, desc, job._source_submission_frame);
            if (job._session_id != 0u && Render::g_pGfxContext != nullptr)
                Render::g_pGfxContext->ExecuteCommandBuffer(command_buffer);
            Render::CommandBufferPool::Release(command_buffer);
            RestoreCamera(job);
            if (job._session_id == 0u)
            {
                FailJob(job, AutomationErrors::kCommandFailed, "ImageCaptureService could not start the view capture");
                return;
            }
            job._width = target->Width();
            job._height = target->Height();
            job._output_directory = root / std::format("session_{}", job._session_id);
            job._state = EState::kCapturing;
        }

        bool ViewCaptureService::TryCompleteUICapture(Job &job)
        {
            // ImageCapture commits its completed state before writing the final manifest. Missing/partial files are pending, not proof of completion.
            const auto manifest_path = job._output_directory / "capture.json";
            std::error_code error;
            const auto manifest_size = std::filesystem::file_size(manifest_path, error);
            if (error || manifest_size == 0u || manifest_size > 64u * 1024u)
            {
                return false;
            }
            Vector<u8> bytes;
            String read_error;
            if (!ReadFileBytes(manifest_path, bytes, read_error))
            {
                return false;
            }
            AutomationValue parsed;
            if (!AutomationJson::Read(StringView(reinterpret_cast<const char *>(bytes.data()), bytes.size()), parsed) || !parsed.IsObject())
            {
                return false;
            }
            const auto &manifest = parsed.AsObject();
            const auto state = manifest.find("state");
            const auto format = manifest.find("output_format");
            const auto count = manifest.find("frame_count");
            const auto width = manifest.find("width");
            const auto height = manifest.find("height");
            const auto frames = manifest.find("frames");
            if (state == manifest.end() || !state->second.IsString() || state->second.AsString() != "completed" || format == manifest.end() ||
                !format->second.IsString() || format->second.AsString() != "png" || count == manifest.end() || !count->second.IsInt() ||
                count->second.AsUInt() != 1u || width == manifest.end() || !width->second.IsInt() || height == manifest.end() || !height->second.IsInt() ||
                frames == manifest.end() || !frames->second.IsArray() || frames->second.AsArray().size() != 1u || !frames->second.AsArray().front().IsObject())
            {
                return false;
            }
            const auto &frame = frames->second.AsArray().front().AsObject();
            const auto index = frame.find("capture_index");
            const auto engine_frame = frame.find("engine_frame");
            const auto file = frame.find("file");
            const String expected_file = std::format("view_{}_{:04}.png", job._id, 0u);
            if (index == frame.end() || !index->second.IsInt() || index->second.AsUInt() != 0u || engine_frame == frame.end() ||
                !engine_frame->second.IsInt() || file == frame.end() || !file->second.IsString() || file->second.AsString() != expected_file)
            {
                return false;
            }
            if (engine_frame->second.AsUInt() != job._ui_source_graphics_frame || width->second.AsUInt() != job._width ||
                height->second.AsUInt() != job._height)
            {
                job._ui_metadata["readback_engine_frame"] = engine_frame->second;
                FailJob(job, AutomationErrors::kCaptureNotReady, "ImageCapture receipt does not match the sampled GameView render frame or source extent");
                return true;
            }
            const auto image_path = job._output_directory / expected_file;
            std::ifstream image_file(image_path, std::ios::binary);
            std::array<u8, 24u> header{};
            if (!image_file.read(reinterpret_cast<char *>(header.data()), static_cast<std::streamsize>(header.size())))
            {
                return false;
            }
            constexpr std::array<u8, 8u> kPngSignature{137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
            const auto png_uint = [&header](size_t offset)
            { return (u32(header[offset]) << 24u) | (u32(header[offset + 1u]) << 16u) | (u32(header[offset + 2u]) << 8u) | u32(header[offset + 3u]); };
            if (!std::equal(kPngSignature.begin(), kPngSignature.end(), header.begin()) || header[12] != 'I' || header[13] != 'H' || header[14] != 'D' ||
                header[15] != 'R' || png_uint(16u) != job._width || png_uint(20u) != job._height)
            {
                FailJob(job, AutomationErrors::kCaptureNotReady, "Completed UI capture PNG does not match its recorded source extent");
                return true;
            }
            job._files = {ToChar(image_path.wstring())};
            job._ui_metadata["available"] = AutomationValue(true);
            job._ui_metadata["reason"] = AutomationValue("");
            job._ui_metadata["readback_engine_frame"] = engine_frame->second;
            job._ui_metadata["capture_index"] = AutomationValue(0u);
            job._ui_metadata["width"] = width->second;
            job._ui_metadata["height"] = height->second;
            job._ui_metadata["file"] = AutomationValue(job._files.front());
            job._ui_metadata["manifest"] = AutomationValue(ToChar(manifest_path.wstring()));
            job._state = EState::kCompleted;
            RestoreCamera(job);
            job._ui_capture_target.reset();
            job._ui_source_valid = {};
            if (_active_id == job._id)
            {
                _active_id = 0u;
            }
            return true;
        }

        void ViewCaptureService::Tick()
        {
            if (_active_id != 0u)
            {
                const auto found = _jobs.find(_active_id);
                if (found == _jobs.end())
                {
                    _active_id = 0u;
                }
                else
                {
                    Job &job = found->second;
                    const u64 frame = Application::Get().GetFrameCount();
                    if (job._state == EState::kWaitingCapture && !job._include_ui_metadata &&
                        job._source_submission_frame != Render::kInvalidRenderingFrameId && frame > job._render_frame)
                        BeginCapture(job);
                    else if (job._state == EState::kCapturing)
                    {
                        const Render::ImageCaptureStatus status =
                            Render::ImageCaptureService::GetStatus(job._session_id);
                        switch (status._state)
                        {
                            case Render::EImageCaptureState::kCompleted:
                                if (job._include_ui_metadata)
                                {
                                    TryCompleteUICapture(job);// Completion can precede the final manifest write; keep waiting within the original timeout.
                                }
                                else
                                {
                                    CompleteJob(job, "", "");
                                }
                                break;
                            case Render::EImageCaptureState::kFailed:
                                FailJob(job, AutomationErrors::kCommandFailed,
                                        status._error.empty() ? "view capture failed" : status._error);
                                break;
                            case Render::EImageCaptureState::kCancelled:
                                job._state = EState::kCancelled;
                                RestoreCamera(job);
                                job._ui_capture_target.reset();
                                job._ui_source_valid = {};
                                if (job._include_ui_metadata)
                                {
                                    job._ui_metadata["available"] = AutomationValue(false);
                                    job._ui_metadata["reason"] = AutomationValue("cancelled");
                                }
                                _active_id = 0u;
                                break;
                            default:
                                break;
                        }
                    }

                    if (_active_id != 0u && frame - job._request_frame > kCaptureTimeoutFrames)
                    {
                        if (job._session_id != 0u)
                            Render::ImageCaptureService::Cancel(job._session_id);
                        FailJob(job, AutomationErrors::kTimeout, "view capture timed out");
                    }
                }
            }
            PruneCompletedJobs();
        }

        void ViewCaptureService::RestoreCamera(Job &job)
        {
            if (!job._camera_applied || job._selected_camera == nullptr)
                return;
            if (job._include_ui_metadata)
            {
                // ECS cameras are values, not shared owners. Resolve their native ObjectId before touching a possibly replaced camera.
                auto *selected = dynamic_cast<Render::Camera *>(ObjectRegister::Get().Find(job._ui_selected_camera_id));
                auto *previous = dynamic_cast<Render::Camera *>(ObjectRegister::Get().Find(job._ui_previous_camera_id));
                if (Render::Camera::sCurrent == job._selected_camera)
                {
                    Render::Camera::sCurrent = previous;
                }
                if (selected != nullptr)
                {
                    selected->OutputSize(static_cast<u16>(job._previous_width), static_cast<u16>(job._previous_height));
                }
                job._camera_applied = false;
                return;
            }
            if (Render::Camera::sCurrent == job._selected_camera)
                Render::Camera::sCurrent = job._previous_camera;
            job._selected_camera->OutputSize(static_cast<u16>(job._previous_width),
                                             static_cast<u16>(job._previous_height));
            job._camera_applied = false;
        }

        void ViewCaptureService::FailJob(Job &job, String code, String message)
        {
            job._state = EState::kFailed;
            job._error_code = std::move(code);
            job._error_message = std::move(message);
            job._ui_capture_target.reset();
            job._ui_source_valid = {};
            if (job._include_ui_metadata)
            {
                job._ui_metadata["available"] = AutomationValue(false);
                job._ui_metadata["reason"] = AutomationValue(job._error_code);
            }
            if (job._session_id != 0u)
                Render::ImageCaptureService::Cancel(job._session_id);
            RestoreCamera(job);
            if (_active_id == job._id)
                _active_id = 0u;
            LOG_WARNING("[Automation] view capture failed: id={} code={} message={}", job._id, job._error_code,
                        job._error_message);
        }

        void ViewCaptureService::CompleteJob(Job &job, String code, String message)
        {
            (void) code;
            (void) message;
            job._state = EState::kCompleted;
            job._files.clear();
            std::error_code filesystem_error;
            if (std::filesystem::is_directory(job._output_directory, filesystem_error))
            {
                for (const auto &entry : std::filesystem::recursive_directory_iterator(job._output_directory,
                                                                                        filesystem_error))
                {
                    if (entry.is_regular_file() && IsPng(entry.path()))
                        job._files.emplace_back(ToChar(entry.path().wstring()));
                }
            }
            std::sort(job._files.begin(), job._files.end());
            RestoreCamera(job);
            if (_active_id == job._id)
                _active_id = 0u;
        }

        void ViewCaptureService::PruneCompletedJobs()
        {
            while (_jobs.size() > kMaxRetainedJobs)
            {
                auto oldest = _jobs.end();
                for (auto it = _jobs.begin(); it != _jobs.end(); ++it)
                {
                    if (it->second._state == EState::kCompleted || it->second._state == EState::kFailed ||
                        it->second._state == EState::kCancelled)
                    {
                        if (oldest == _jobs.end() || it->first < oldest->first)
                            oldest = it;
                    }
                }
                if (oldest == _jobs.end())
                    break;
                _jobs.erase(oldest);
            }
        }

        AutomationResult ViewCaptureService::GetStatus(u64 capture_id) const
        {
            const auto found = _jobs.find(capture_id);
            if (found == _jobs.end())
            {
                AutomationError error = AutomationError::Make(AutomationErrors::kCaptureNotFound,
                                                              "view capture was not found");
                error._details.emplace("capture_id", AutomationValue(capture_id));
                return AutomationResult::Fail(std::move(error));
            }
            return AutomationResult::Ok(BuildStatus(found->second));
        }

        AutomationResult ViewCaptureService::Read(u64 capture_id, u64 max_bytes) const
        {
            const auto found = _jobs.find(capture_id);
            if (found == _jobs.end())
            {
                AutomationError error = AutomationError::Make(AutomationErrors::kCaptureNotFound,
                                                              "view capture was not found");
                error._details.emplace("capture_id", AutomationValue(capture_id));
                return AutomationResult::Fail(std::move(error));
            }
            const Job &job = found->second;
            if (job._state != EState::kCompleted)
            {
                AutomationError error = AutomationError::Make(AutomationErrors::kCaptureNotReady,
                                                              "view capture is not completed");
                error._details.emplace("capture_id", AutomationValue(capture_id));
                error._details.emplace("state", AutomationValue(StateToString(job._state)));
                return AutomationResult::Fail(std::move(error));
            }
            if (job._files.empty())
                return AutomationResult::Fail(AutomationErrors::kCaptureNotFound,
                                              "view capture has no image files");

            const u64 limit = std::clamp(max_bytes == 0u ? kDefaultReadMaxBytes : max_bytes, 1ull,
                                         kHardReadMaxBytes);
            const AutomationValue status_value = BuildStatus(job);
            AutomationObject result = status_value.AsObject();
            const std::filesystem::path file_path(ToWChar(job._files.front()));
            std::error_code filesystem_error;
            const u64 file_bytes = std::filesystem::file_size(file_path, filesystem_error);
            if (filesystem_error)
                return AutomationResult::Fail(AutomationErrors::kCommandFailed,
                                              std::format("failed to stat capture file: {}", filesystem_error.message()));
            result.emplace("image_bytes", AutomationValue(file_bytes));
            if (file_bytes <= limit)
            {
                Vector<u8> bytes;
                String read_error;
                if (!ReadFileBytes(file_path, bytes, read_error))
                    return AutomationResult::Fail(AutomationErrors::kCommandFailed, std::move(read_error));
                result.emplace("image_available", AutomationValue(true));
                result.emplace("mime_type", AutomationValue("image/png"));
                result.emplace("image_base64", AutomationValue(EncodeBase64(bytes)));
            }
            else
            {
                result.emplace("image_available", AutomationValue(false));
                result.emplace("image_error", AutomationValue(AutomationErrors::kArtifactTooLarge));
                result.emplace("read_limit_bytes", AutomationValue(limit));
            }
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        AutomationResult ViewCaptureService::Cancel(u64 capture_id)
        {
            const auto found = _jobs.find(capture_id);
            if (found == _jobs.end())
            {
                AutomationError error = AutomationError::Make(AutomationErrors::kCaptureNotFound,
                                                              "view capture was not found");
                error._details.emplace("capture_id", AutomationValue(capture_id));
                return AutomationResult::Fail(std::move(error));
            }
            Job &job = found->second;
            if (job._state == EState::kCompleted || job._state == EState::kFailed ||
                job._state == EState::kCancelled)
                return AutomationResult::Ok(BuildStatus(job));
            if (job._session_id != 0u)
                Render::ImageCaptureService::Cancel(job._session_id);
            job._state = EState::kCancelled;
            RestoreCamera(job);
            job._ui_capture_target.reset();
            job._ui_source_valid = {};
            if (job._include_ui_metadata)
            {
                job._ui_metadata["available"] = AutomationValue(false);
                job._ui_metadata["reason"] = AutomationValue("cancelled");
            }
            if (_active_id == job._id)
                _active_id = 0u;
            return AutomationResult::Ok(BuildStatus(job));
        }

        void ViewCaptureService::Shutdown()
        {
            if (_active_id != 0u)
            {
                const auto found = _jobs.find(_active_id);
                if (found != _jobs.end())
                {
                    if (found->second._session_id != 0u)
                        Render::ImageCaptureService::Cancel(found->second._session_id);
                    RestoreCamera(found->second);
                    found->second._state = EState::kCancelled;
                }
                _active_id = 0u;
            }
            _jobs.clear();
        }

        u64 ViewCaptureService::LastCompletedCaptureId() const
        {
            u64 latest = 0u;
            for (const auto &[id, job] : _jobs)
            {
                if (job._state == EState::kCompleted && id > latest)
                    latest = id;
            }
            return latest;
        }

        AutomationValue ViewCaptureService::BuildStatus(const Job &job) const
        {
            AutomationObject result;
            result.emplace("capture_id", AutomationValue(job._id));
            result.emplace("state", AutomationValue(StateToString(job._state)));
            result.emplace("view_kind", AutomationValue(ViewKindToString(job._view_kind)));
            result.emplace("camera_guid", AutomationValue(job._camera_guid));
            result.emplace("camera_name", AutomationValue(job._camera_name));
            result.emplace("width", AutomationValue(job._width));
            result.emplace("height", AutomationValue(job._height));
            result.emplace("request_frame", AutomationValue(job._request_frame));
            result.emplace("frame_index", AutomationValue(job._render_frame));
            result.emplace("scene_guid", AutomationValue(job._scene_guid));
            result.emplace("scene_revision", AutomationValue(job._scene_revision));
            result.emplace("run_id", AutomationValue(job._run_id));
            result.emplace("run_instance", AutomationValue(job._run_instance));
            result.emplace("gameplay_step", AutomationValue(job._gameplay_step));
            result.emplace("camera_position", AutomationValue(AutomationArray{
                AutomationValue(static_cast<f64>(job._camera_position.x)),
                AutomationValue(static_cast<f64>(job._camera_position.y)),
                AutomationValue(static_cast<f64>(job._camera_position.z))}));
            result.emplace("camera_forward", AutomationValue(AutomationArray{
                AutomationValue(static_cast<f64>(job._camera_forward.x)),
                AutomationValue(static_cast<f64>(job._camera_forward.y)),
                AutomationValue(static_cast<f64>(job._camera_forward.z))}));
            result.emplace("camera_orthographic", AutomationValue(job._camera_orthographic));
            result.emplace("camera_size", AutomationValue(static_cast<f64>(job._camera_size)));
            result.emplace("camera_near", AutomationValue(static_cast<f64>(job._camera_near)));
            result.emplace("camera_far", AutomationValue(static_cast<f64>(job._camera_far)));
            result.emplace("session_id", AutomationValue(job._session_id));
            result.emplace("output_directory", AutomationValue(ToChar(job._output_directory.wstring())));
            if (!job._error_code.empty())
            {
                result.emplace("error_code", AutomationValue(job._error_code));
                result.emplace("error_message", AutomationValue(job._error_message));
            }
            AutomationArray files;
            for (const String &file : job._files)
                files.emplace_back(AutomationValue(file));
            result.emplace("files", AutomationValue(std::move(files)));
            if (job._include_ui_metadata)
            {
                result.emplace("ui_metadata", AutomationValue(job._ui_metadata));
            }
            return AutomationValue(std::move(result));
        }
    }// namespace Editor
}// namespace Ailu
