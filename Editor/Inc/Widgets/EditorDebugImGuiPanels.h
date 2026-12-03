#pragma once

namespace Ailu::Editor
{
    class EditorLayer;

    // Groups the EditorLayer's legacy ImGui debug-panel drawing behind a static facade.
    class EditorDebugImGuiPanels
    {
    public:
        static void Draw(EditorLayer &layer, bool is_packaging_player);

        static void InitializeProfileWindow();
        static void ShutdownProfileWindow();
    };
}
