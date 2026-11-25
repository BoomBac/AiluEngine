#include "Automation/ViewCaptureService.h"

#include "EditorApp.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Utils.h"
#include "Project/ProjectManager.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderPipeline.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <format>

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
                String extension = path.extension().string();
                std::transform(extension.begin(), extension.end(), extension.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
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

            Job job;
            job._id = _next_id++;
            job._view_kind = options._view_kind;
            job._camera_guid = options._camera_guid;
            job._requested_width = options._width;
            job._requested_height = options._height;
            job._run_id = options._run_id;
            job._gameplay_step = options._gameplay_step;
            job._request_frame = Application::Get().GetFrameCount();

            SceneManagement::Scene *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "no scene is open");
            job._scene_guid = scene->AssetGuid().ToString();
            job._scene_revision = scene->EditRevision();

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
            Render::Camera *camera = nullptr;
            AutomationError error;
            if (!ResolveCamera(job, camera, error))
            {
                FailJob(job, error._code, error._message);
                return;
            }

            job._previous_camera = Render::Camera::sCurrent;
            job._selected_camera = camera;
            const auto previous_size = camera->OutputSize();
            job._previous_width = previous_size.x;
            job._previous_height = previous_size.y;
            camera->OutputSize(static_cast<u16>(job._width), static_cast<u16>(job._height));
            Render::Camera::sCurrent = camera;
            job._camera_applied = true;
            job._render_frame = Application::Get().GetFrameCount();
            job._state = EState::kWaitingCapture;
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
            Render::RenderTexture *target = pipeline != nullptr
                ? (job._view_kind == EViewKind::kGame ? pipeline->GetGameViewTarget() : pipeline->GetTarget(0))
                : nullptr;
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
            desc._write_manifest = false;
            // Capture the displayed camera output. Renderer presentation is display-linear; HUD output is already sRGB encoded.
            desc._tone_map_hdr = false;

            Render::ImageCaptureTextureDesc source;
            source._debug_name = "AutomationViewCapture";
            source._has_explicit_restore_state = true;
            // Renderer presentation and HUD output stages publish shader-readable textures.
            source._restore_state = Render::EResourceState::kAllShaderResource;

            auto command_buffer = Render::CommandBufferPool::Get("AutomationViewCapture");
            job._session_id = Render::ImageCaptureService::CaptureOnce(*command_buffer, target, source, desc);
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
                    if (job._state == EState::kWaitingCapture && frame > job._render_frame)
                        BeginCapture(job);
                    else if (job._state == EState::kCapturing)
                    {
                        const Render::ImageCaptureStatus status =
                            Render::ImageCaptureService::GetStatus(job._session_id);
                        switch (status._state)
                        {
                            case Render::EImageCaptureState::kCompleted:
                                CompleteJob(job, "", "");
                                break;
                            case Render::EImageCaptureState::kFailed:
                                FailJob(job, AutomationErrors::kCommandFailed,
                                        status._error.empty() ? "view capture failed" : status._error);
                                break;
                            case Render::EImageCaptureState::kCancelled:
                                job._state = EState::kCancelled;
                                RestoreCamera(job);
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
            return AutomationValue(std::move(result));
        }
    }// namespace Editor
}// namespace Ailu
