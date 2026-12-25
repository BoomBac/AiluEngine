#include <optional>
#include <fstream>
#include "Automation/EditorTestHarness.h"
#include "Common/CameraControllers.h"
#include "EditorApp.h"
#include "E2eFrameCapture.h"
#include "GpuMemoryAllocatorBaselineProbe.h"
#include "Physics3DDeliveryRun.h"
#include "VfxPreviewLifecycleSmoke.h"
#include "VfxEditorLifecycleSmoke.h"
#include "AnimationEditorLifecycleSmoke.h"
#include "WidgetEditorLifecycleSmoke.h"
#include "Framework/Common/Log.h"

#include <exception>

namespace Ailu::Editor
{
    struct EditorTestHarness::Impl
    {
        Options _options;
        std::unique_ptr<Tests::E2eFrameCapture> _frames;
        std::unique_ptr<Tests::Physics3DDelivery::ApplicationRun> _physics;
        std::unique_ptr<Tests::VfxPreviewLifecycleSmoke::ApplicationRun> _vfx_preview_lifecycle;
        std::unique_ptr<Tests::GpuMemoryAllocatorBaselineProbe> _creation_probe;
        bool _e2e_passed = true;
        bool _physics_passed = true;
        bool _vfx_preview_lifecycle_passed = true;
        EditorApp *_app = nullptr;
        Delegate<>::Handle _vfx_editor_handle = Delegate<>::kInvalidHandle;
        bool _vfx_editor_finished = false;
        bool _vfx_editor_passed = false;
        Delegate<>::Handle _animation_editor_handle = Delegate<>::kInvalidHandle;
        bool _animation_editor_finished = false;
        bool _animation_editor_passed = false;
        Delegate<>::Handle _widget_editor_handle = Delegate<>::kInvalidHandle;
        bool _widget_editor_finished = false;
        bool _widget_editor_passed = false;
    };

    EditorTestHarness::EditorTestHarness(EditorApp &app, Options options) : _impl(std::make_unique<Impl>())
    {
        _impl->_options = std::move(options);
        const auto &config = _impl->_options;
        if (config._physics_output) _impl->_physics = std::make_unique<Tests::Physics3DDelivery::ApplicationRun>(app, *config._physics_output);
        if (config._vfx_preview_lifecycle_output)
            _impl->_vfx_preview_lifecycle =
                std::make_unique<Tests::VfxPreviewLifecycleSmoke::ApplicationRun>(app, *config._vfx_preview_lifecycle_output);
        if (config._vfx_editor_lifecycle_output)
        {
            _impl->_app = &app;
            _impl->_vfx_editor_handle = app._before_update.Subscribe([this, &app]
            {
                // Let the first native frame initialize controls, then test destructive asset reload before admission of the next frame.
                if (_impl->_vfx_editor_finished || app.GetFrameCount() == 0u)
                {
                    return;
                }
                _impl->_vfx_editor_finished = true;
                app.WaitForPendingRenderFrame();
                try
                {
                    _impl->_vfx_editor_passed = Tests::VfxEditorLifecycleSmoke::Run(
                            app, *_impl->_options._vfx_editor_lifecycle_output, *_impl->_options._vfx_editor_project);
                }
                catch (const std::exception &error)
                {
                    LOG_ERROR("VFX editor lifecycle fixture failed: {}", error.what());
                }
                catch (...)
                {
                    LOG_ERROR("VFX editor lifecycle fixture failed with a non-standard exception");
                }
                if (!_impl->_vfx_editor_passed || !Tests::VfxEditorLifecycleSmoke::HoldRequested())
                {
                    app.RequestExit();
                }
            });
        }
        if (config._widget_editor_lifecycle_output)
        {
            _impl->_app = &app;
            _impl->_widget_editor_handle = app._after_update.Subscribe([this, &app]
            {
                if (_impl->_widget_editor_finished)
                    return;
                _impl->_widget_editor_finished = true;
                // The fixture changes editor-owned snapshots, never advances Scene/render itself.
                app.WaitForPendingRenderFrame();
                try
                {
                    _impl->_widget_editor_passed =
                        Tests::WidgetEditorLifecycleSmoke::Run(app, *_impl->_options._widget_editor_lifecycle_output,
                                                              *_impl->_options._widget_editor_project);
                }
                catch (const std::exception &error)
                {
                    LOG_ERROR("Widget editor lifecycle fixture failed: {}", error.what());
                }
                app.RequestExit();
            });
        }
        if (config._animation_editor_lifecycle_output)
        {
            _impl->_app = &app;
            _impl->_animation_editor_handle = app._after_update.Subscribe([this, &app]
            {
                if (_impl->_animation_editor_finished)
                    return;
                _impl->_animation_editor_finished = true;
                // The fixture changes editor-owned snapshots, never advances Scene/render itself.
                app.WaitForPendingRenderFrame();
                try
                {
                    _impl->_animation_editor_passed =
                        Tests::AnimationEditorLifecycleSmoke::Run(app, *_impl->_options._animation_editor_lifecycle_output,
                                                                 *_impl->_options._animation_editor_project);
                }
                catch (const std::exception &error)
                {
                    LOG_ERROR("Animation editor lifecycle fixture failed: {}", error.what());
                }
                app.RequestExit();
            });
        }
        if (!config._e2e_output) return;
        if (!config._background) Tests::E2eFrameCapture::AwaitForeground(app, config._e2e_output->parent_path() / "ready.json");
        auto &controller = app.GetSceneCameraController();
        controller.SnapTo(app.GetEditorConfig()._position, app.GetEditorConfig()._rotation);
        controller._lerp_speed_multifactor = 0;
        controller._is_receive_input = false;
        std::optional<Tests::RenderCpuBenchmarkConfig> render_cpu_config;
        if (config._render_cpu_config)
        {
            render_cpu_config = Tests::RenderCpuBenchmarkConfig::Load(*config._render_cpu_config);
            const auto &pose = render_cpu_config->_camera_pose;
            controller.SnapTo(pose._position, pose.PitchDegrees(), pose.YawDegrees());
        }
        _impl->_frames = std::make_unique<Tests::E2eFrameCapture>(app, config._warmup_frames, config._sample_frames,
            [&app, dynamic = config._dynamic](u32 frame)
            {
                const auto &camera_config = app.GetEditorConfig();
                auto position = camera_config._position;
                if (dynamic) position.x += std::sin(static_cast<float>(frame % 120) * 6.28318530718f / 120.0f);
                app.GetSceneCameraController().SnapTo(position, camera_config._rotation);
            }, std::move(render_cpu_config), config._background);
    }

    EditorTestHarness::~EditorTestHarness()
    {
        if (_impl->_app != nullptr && _impl->_vfx_editor_handle != Delegate<>::kInvalidHandle)
        {
            _impl->_app->_before_update.Unsubscribe(_impl->_vfx_editor_handle);
        }
        if (_impl->_app != nullptr && _impl->_animation_editor_handle != Delegate<>::kInvalidHandle)
            _impl->_app->_after_update.Unsubscribe(_impl->_animation_editor_handle);
        if (_impl->_app != nullptr && _impl->_widget_editor_handle != Delegate<>::kInvalidHandle)
            _impl->_app->_after_update.Unsubscribe(_impl->_widget_editor_handle);
    }

    void EditorTestHarness::FinishCapture()
    {
        if (_impl->_app != nullptr && _impl->_vfx_editor_handle != Delegate<>::kInvalidHandle)
        {
            _impl->_app->_before_update.Unsubscribe(_impl->_vfx_editor_handle);
            _impl->_vfx_editor_handle = Delegate<>::kInvalidHandle;
        }
        if (_impl->_app != nullptr && _impl->_widget_editor_handle != Delegate<>::kInvalidHandle)
        {
            _impl->_app->_after_update.Unsubscribe(_impl->_widget_editor_handle);
            _impl->_widget_editor_handle = Delegate<>::kInvalidHandle;
        }
        const auto &config = _impl->_options;
        if (_impl->_app != nullptr && _impl->_animation_editor_handle != Delegate<>::kInvalidHandle)
        {
            _impl->_app->_after_update.Unsubscribe(_impl->_animation_editor_handle);
            _impl->_animation_editor_handle = Delegate<>::kInvalidHandle;
        }
        _impl->_physics_passed = !config._physics_output ||
            (_impl->_physics->Passed() && Tests::E2eFrameCapture::CaptureScene(*config._physics_output / "final-frame"));
        _impl->_physics.reset();
        if (_impl->_vfx_preview_lifecycle)
        {
            _impl->_vfx_preview_lifecycle->FinishCapture();
            _impl->_vfx_preview_lifecycle_passed = _impl->_vfx_preview_lifecycle->FinishShutdown();
            _impl->_vfx_preview_lifecycle.reset();
        }
        _impl->_e2e_passed = !config._e2e_output ||
            (_impl->_frames->Write(*config._e2e_output) && Tests::E2eFrameCapture::CaptureScene(config._e2e_output->parent_path() / "golden"));
        _impl->_frames.reset();
        if (config._e2e_output && _impl->_e2e_passed && Tests::GpuMemoryAllocatorBaselineProbe::IsEnabled())
        {
            _impl->_creation_probe = std::make_unique<Tests::GpuMemoryAllocatorBaselineProbe>();
            _impl->_e2e_passed = _impl->_creation_probe->Run(config._e2e_output->parent_path() / "creation-probe");
        }
    }

    bool EditorTestHarness::FinishShutdown()
    {
        if (_impl->_creation_probe)
        {
            _impl->_e2e_passed = _impl->_creation_probe->Finish() && _impl->_e2e_passed;
            _impl->_creation_probe.reset();
        }
        if (_impl->_options._physics_output)
        {
            const auto allocations = Physics3DRuntime::GetLiveSdkAllocationCount(), errors = Physics3DRuntime::GetSdkErrorCount();
            _impl->_physics_passed &= allocations == 0 && errors == 0;
            std::ofstream(*_impl->_options._physics_output / "lifecycle.json") << "{\"natural_exit\":true,\"sdk_allocations\":" << allocations
                << ",\"sdk_errors\":" << errors << ",\"passed\":" << (_impl->_physics_passed ? "true" : "false") << "}\n";
        }
        const bool animation_passed = !_impl->_options._animation_editor_lifecycle_output ||
            (_impl->_animation_editor_finished && _impl->_animation_editor_passed);
        const bool widget_passed = !_impl->_options._widget_editor_lifecycle_output ||
            (_impl->_widget_editor_finished && _impl->_widget_editor_passed);
        const bool vfx_editor_passed = !_impl->_options._vfx_editor_lifecycle_output ||
            (_impl->_vfx_editor_finished && _impl->_vfx_editor_passed);
        return vfx_editor_passed && _impl->_e2e_passed && _impl->_physics_passed && _impl->_vfx_preview_lifecycle_passed && animation_passed && widget_passed;
    }
}
