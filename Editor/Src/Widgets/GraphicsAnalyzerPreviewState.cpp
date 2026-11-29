#include "Widgets/GraphicsAnalyzerPreviewState.h"
#include "EditorApp.h"

namespace Ailu::Editor
{
    Ref<GraphicsAnalyzerPreviewState> GetGraphicsAnalyzerPreviewState()
    {
        auto *editor = dynamic_cast<EditorApp *>(&Application::Get());
        return editor != nullptr ? editor->GetGraphicsAnalyzerPreviewState() : nullptr;
    }
}
