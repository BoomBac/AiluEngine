#pragma once

#include "Framework/Common/Application.h"
#include "Framework/Common/Path.h"

namespace Ailu
{
    class PlayerRunProbe;

    class PlayerApp : public Application
    {
    public:
        int Initialize() final;
        void Finalize() final;
        void SetRunProbe(PlayerRunProbe *probe, const Path &user_data_root);
        void SetLaunchGraphicsMode(EApplicationGraphicsMode mode) { _launch_graphics_mode = mode; }
        const String &StartupSceneUri() const { return _startup_scene_path; }

    private:
        bool OnWindowResize(WindowResizeEvent &e) final;
        bool LoadLaunchConfig(ApplicationInitContext &init_context, Build::PackageManifest &manifest);
        void BindActiveSceneCamera() const;
        void UpdateStreamingSource() const;

    private:
        WString _launch_config_path;
        String _startup_scene_path;
        WString _engine_root_path;
        WString _project_root_path;
        WString _user_data_root;
        u32 _window_width = 1600u;
        u32 _window_height = 900u;
        bool _development_mode = false;
        EApplicationGraphicsMode _launch_graphics_mode = EApplicationGraphicsMode::kWindowed;
        PlayerRunProbe *_run_probe = nullptr;
        Path _probe_user_data_root;
        bool _log_initialized = false;
        bool _application_initialize_started = false;
        bool _finalization_started = false;
        u32 _streaming_source_subscription = 0u;
    };
}
