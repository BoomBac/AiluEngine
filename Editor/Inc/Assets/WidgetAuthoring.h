#pragma once

#include "Assets/AssetEditor.h"
#include "Assets/WidgetAssetValidation.h"

namespace Ailu::Editor::WidgetAuthoring
{
    struct Result
    {
        bool _success = false;
        bool _reused = false;
        Guid _guid = Guid::EmptyGuid();
        String _code;
        String _message;
        Vector<WidgetValidationDiagnostic> _diagnostics;
    };

    // Main-thread Editor workflows. A body uses the existing _design_size/_root document fields, without an asset header.
    Result Create(const String &asset_uri, const String &widget_json = {});
    Result RegisterExisting(const String &asset_uri);
}
