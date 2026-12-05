#pragma once
#include <filesystem>

namespace Ailu::Editor { class EditorApp; }
namespace Ailu::Tests::WidgetEditorLifecycleSmoke
{
    // Invoked only at the joined Editor harness safe point; does not advance Scene or render frames.
    bool Run(Editor::EditorApp &app, const std::filesystem::path &fresh_output, const std::filesystem::path &expected_project);
}
