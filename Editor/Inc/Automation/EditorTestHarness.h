#pragma once

#include "Framework/Core/CoreMinimal.h"
#include <filesystem>
#include <memory>
#include <optional>

namespace Ailu::Editor
{
    class EditorApp;

    // Application acceptance driver, linked only by Debug Editor or the explicit test executable. Its implementation belongs to Test.
    class EditorTestHarness final
    {
    public:
        struct Options
        {
            std::optional<std::filesystem::path> _e2e_output;
            std::optional<std::filesystem::path> _render_cpu_config;
            std::optional<std::filesystem::path> _physics_output;
            std::optional<std::filesystem::path> _vfx_preview_lifecycle_output;
            std::optional<std::filesystem::path> _vfx_editor_lifecycle_output;
            std::optional<std::filesystem::path> _vfx_editor_project;
            std::optional<std::filesystem::path> _animation_editor_lifecycle_output;
            std::optional<std::filesystem::path> _animation_editor_project;
            std::optional<std::filesystem::path> _widget_editor_lifecycle_output;
            std::optional<std::filesystem::path> _widget_editor_project;
            u32 _warmup_frames = 0;
            u32 _sample_frames = 0;
            bool _dynamic = false;
            bool _background = false;
        };

        EditorTestHarness(EditorApp &app, Options options);
        ~EditorTestHarness();
        void FinishCapture();
        bool FinishShutdown();

    private:
        struct Impl;
        std::unique_ptr<Impl> _impl;
    };
}
