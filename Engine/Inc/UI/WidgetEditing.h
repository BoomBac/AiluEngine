#pragma once

#include "Assets/WidgetAssetValidation.h"
#include "Framework/Core/SmartPtr.h"

namespace Ailu
{
    class WidgetAsset;

    // Main-thread authoring only. These functions never register, publish, save, or change the source tree.
    AILU_API String SerializeWidgetAuthoringBody(const WidgetAsset &asset);
    AILU_API String DescribeWidgetAuthoringSchema();
    AILU_API bool ValidateWidgetAuthoringJson(const String &json, const WString &asset_path, Vector<WidgetValidationDiagnostic> &diagnostics);
    AILU_API Ref<WidgetAsset> PrepareWidgetAssetPatch(const WidgetAsset &source, const String &operations_json,
                                                    Vector<WidgetValidationDiagnostic> &diagnostics);
}