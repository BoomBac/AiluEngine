#pragma once
#include <filesystem>

namespace Ailu::Editor { class EditorApp; }
namespace Ailu::Tests::AnimationEditorLifecycleSmoke
{
    // Runs only at the Integration-owned, joined Editor test-harness safe point. No frame advancement or visual acceptance.
    // expected_project is supplied by the trusted runner from its own task manifest.project.
    bool Run(Editor::EditorApp &app, const std::filesystem::path &fresh_output, const std::filesystem::path &expected_project);
}
