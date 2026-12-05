#pragma once

#include "Assets/WidgetAssetValidation.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/Guid.h"

namespace Ailu
{
    class WidgetAsset;

    // Main-thread authoring only. These functions never register, publish, save, or change the source tree.
    AILU_API String SerializeWidgetAuthoringBody(const WidgetAsset &asset);
    AILU_API String DescribeWidgetAuthoringSchema();
    AILU_API bool ValidateWidgetAuthoringJson(const String &json, const WString &asset_path, Vector<WidgetValidationDiagnostic> &diagnostics);
    AILU_API Ref<WidgetAsset> PrepareWidgetAssetPatch(const WidgetAsset &source, const String &operations_json,
                                                    Vector<WidgetValidationDiagnostic> &diagnostics);
    // Copy/bake only: no linked asset references or mutable nodes are shared. Output operations use the existing patch transaction.
    AILU_API String InspectWidgetStyle(const WidgetAsset &asset, const Guid &element_guid, Vector<WidgetValidationDiagnostic> &diagnostics);
    AILU_API bool PrepareWidgetTemplateCopy(const WidgetAsset &source, const Guid &source_element, const WidgetAsset &destination,
                                           const Guid &parent, u32 index, const String &slot_json, String &operations_json, String &guid_map_json,
                                           Vector<WidgetValidationDiagnostic> &diagnostics);
    AILU_API bool PrepareWidgetStyleCopy(const WidgetAsset &source, const Guid &source_element, const WidgetAsset &destination,
                                        const Guid &destination_element, String &operations_json, Vector<WidgetValidationDiagnostic> &diagnostics);
}