#pragma once

#include "Framework/Common/Application.h"

namespace Ailu
{
    class PlayerApp : public Application
    {
    public:
        int Initialize() final;
        void Finalize() final;

    private:
        bool OnWindowResize(WindowResizeEvent &e) final;
        bool LoadLaunchConfig(ApplicationInitContext &init_context, Build::PackageManifest &manifest);
        void BindActiveSceneCamera() const;

    private:
        WString _launch_config_path;
        String _startup_scene_path;
        WString _engine_root_path;
        WString _project_root_path;
        WString _user_data_root;
        u32 _window_width = 1600u;
        u32 _window_height = 900u;
        bool _development_mode = false;
    };
}
