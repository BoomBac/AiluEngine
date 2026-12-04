#pragma once
#include <filesystem>

namespace Ailu::Editor { class EditorApp; }
namespace Ailu::Tests::AnimationEditorLifecycleSmoke
{
    // Runs only at the Integration-owned, joined Editor test-harness safe point. No frame advancement or visual acceptance.
    bool Run(Editor::EditorApp &app, const std::filesystem::path &fresh_output);
}
