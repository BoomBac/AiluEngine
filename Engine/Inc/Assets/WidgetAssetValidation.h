#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"

namespace Ailu
{
    class WidgetAsset;

    struct AILU_API WidgetValidationDiagnostic
    {
        String _code;
        WString _asset_path;
        String _element_path;
        String _actual_type;
        String _expected_type;
        String _message;
    };

    // Validate the existing WidgetAssetDocument representation before invoking reflected UI deserialization.
    // Diagnostics are appended; no file, asset registration, or runtime widget is created by these checks.
    AILU_API bool ValidateWidgetDocumentJson(const String &json, const WString &asset_path, Vector<WidgetValidationDiagnostic> &diagnostics);
    AILU_API bool ValidateWidgetDocumentFile(const WString &asset_path, Vector<WidgetValidationDiagnostic> &diagnostics);
    AILU_API bool ValidateWidgetAsset(const WidgetAsset &asset, const WString &asset_path, Vector<WidgetValidationDiagnostic> &diagnostics);
}
