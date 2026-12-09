#pragma once
#include <filesystem>

namespace Ailu::Editor
{
    class EditorApp;
}
namespace Ailu::Tests::VfxEditorLifecycleSmoke
{
    // Explicit opt-in for background native UI acceptance after the business fixture passes.
    bool HoldRequested();
    // Joined owner-thread business acceptance; no synthetic native-input or visual PASS claims.
    bool Run(Editor::EditorApp &app, const std::filesystem::path &fresh_output, const std::filesystem::path &expected_project);
}// namespace Ailu::Tests::VfxEditorLifecycleSmoke
