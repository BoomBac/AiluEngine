#pragma once
#ifndef __VIEW_CAPTURE_SERVICE_H__
#define __VIEW_CAPTURE_SERVICE_H__

#include "Automation/AutomationTypes.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/String.h"
#include "Render/ImageCapture/ImageCaptureTypes.h"
#include "Scene/SceneLifetimeReference.h"
#include "UI/GameUI.h"

#include <filesystem>
#include <functional>
#include <memory>

namespace Ailu
{
    namespace Render
    {
        class Camera;
        class RenderTexture;
    }
    namespace Editor
    {
        // Async SceneView/GameView/camera capture built on ImageCaptureService.
        // One job is active at a time; completed metadata is bounded and files
        // live under <project>/Saved/Automation/ViewCapture.
        class ViewCaptureService final : public NonCopyable
        {
        public:
            ~ViewCaptureService();

            enum class EViewKind
            {
                kScene,
                kGame,
                kCamera,
            };

            struct RequestOptions
            {
                EViewKind _view_kind = EViewKind::kGame;
                String _camera_guid;
                u32 _width = 0u;
                u32 _height = 0u;
                String _run_id;
                String _run_instance;
                u64 _gameplay_step = 0u;
                bool _include_ui_metadata = false;
                Vector<UI::GameUIHandle> _widget_handles;
                // Trusted weak-run/step/Scene validator. Called on Main only before readback is queued.
                std::function<bool()> _ui_source_valid;
            };

            AutomationResult Request(const RequestOptions &options);
            AutomationResult GetStatus(u64 capture_id) const;
            AutomationResult Read(u64 capture_id, u64 max_bytes) const;
            AutomationResult Cancel(u64 capture_id);
            void BeforeRender();
            void AfterRender();
            void Tick();
            void Shutdown();

            u64 LastCompletedCaptureId() const;
            static bool ParseViewKind(StringView text, EViewKind &out);

        private:
            enum class EState
            {
                kWaitingForRender,
                kWaitingCapture,
                kCapturing,
                kCompleted,
                kFailed,
                kCancelled,
            };

            struct Job
            {
                u64 _id = 0u;
                EViewKind _view_kind = EViewKind::kGame;
                String _camera_guid;
                String _camera_name;
                u32 _requested_width = 0u;
                u32 _requested_height = 0u;
                u32 _width = 0u;
                u32 _height = 0u;
                u64 _request_frame = 0u;
                u64 _render_frame = 0u;
                u64 _source_submission_frame = ~u64(0);
                u64 _scene_revision = 0u;
                String _scene_guid;
                String _run_id;
                String _run_instance;
                u64 _gameplay_step = 0u;
                Vector3f _camera_position = Vector3f::kZero;
                Vector3f _camera_forward = Vector3f::kForward;
                bool _camera_orthographic = false;
                f32 _camera_size = 0.0f;
                f32 _camera_near = 0.0f;
                f32 _camera_far = 0.0f;
                EState _state = EState::kWaitingForRender;
                Render::ImageCaptureSessionId _session_id = 0u;
                std::filesystem::path _output_directory;
                Vector<String> _files;
                String _error_code;
                String _error_message;
                Render::Camera *_previous_camera = nullptr;
                Render::Camera *_selected_camera = nullptr;
                u32 _previous_width = 0u;
                u32 _previous_height = 0u;
                bool _camera_applied = false;
                bool _include_ui_metadata = false;
                Vector<UI::GameUIHandle> _widget_handles;
                std::function<bool()> _ui_source_valid;
                std::weak_ptr<SceneManagement::SceneLifetimeReference> _ui_scene_lifetime;
                ObjectId _ui_scene_id = kInvalidObjectId;
                ObjectId _ui_previous_camera_id = kInvalidObjectId;
                ObjectId _ui_selected_camera_id = kInvalidObjectId;
                u64 _ui_source_graphics_frame = 0u;
                AutomationObject _ui_metadata;
                Ref<Render::RenderTexture> _ui_capture_target;
            };

            static const char *StateToString(EState state);
            static const char *ViewKindToString(EViewKind kind);

            bool ResolveCamera(const Job &job, Render::Camera *&camera, AutomationError &error) const;
            void RestoreCamera(Job &job);
            void BeginCapture(Job &job);
            bool IsUISourceCurrent(const Job &job) const;
            bool TryCompleteUICapture(Job &job);
            void FailJob(Job &job, String code, String message);
            void CompleteJob(Job &job, String code, String message);
            void PruneCompletedJobs();
            AutomationValue BuildStatus(const Job &job) const;

            HashMap<u64, Job> _jobs;
            u64 _active_id = 0u;
            u64 _next_id = 1u;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__VIEW_CAPTURE_SERVICE_H__
