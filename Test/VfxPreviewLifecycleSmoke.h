#pragma once

#include <filesystem>
#include <memory>

namespace Ailu::Editor
{
    class EditorApp;
}

namespace Ailu::Tests::VfxPreviewLifecycleSmoke
{
    class ApplicationRun final
    {
    public:
        ApplicationRun(Editor::EditorApp &app, const std::filesystem::path &output_root);
        ~ApplicationRun();

        void FinishCapture();
        bool FinishShutdown();

    private:
        struct Impl;
        std::unique_ptr<Impl> _impl;
    };
}
