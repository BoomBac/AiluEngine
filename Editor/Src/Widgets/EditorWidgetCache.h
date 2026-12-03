#pragma once

#include "Framework/Core/String.h"

namespace Ailu::Editor
{
    inline bool IsTextureCacheCandidate(const String &name)
    {
        return name == "EditorToolbar" || name == "EditorStatusBar" || name == "DockTab" || name.ends_with("_title") ||
               name == "WorldOutline_content" || name == "ObjectDetail_content" || name == "Object Detail_content" ||
               name == "AssetBrowser_content" || name == "Asset Browser_content";
    }
}
