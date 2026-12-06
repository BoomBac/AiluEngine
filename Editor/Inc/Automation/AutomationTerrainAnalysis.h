#pragma once
#include "Automation/AutomationRegistry.h"
#include "Terrain/TerrainAsset.h"

namespace Ailu::Editor::TerrainAutomationAnalysis
{
    void AddQuerySchema(AutomationSchema &schema);
    void AddCaptureSchema(AutomationSchema &schema);
    void AddValidateSchema(AutomationSchema &schema);
    // Caller retains one validated snapshot and resolves instance identity. Translation is zero for local requests.
    AutomationResult Query(const TerrainAsset &asset, const AutomationObject &arguments, Math::Vector3f translation);
    AutomationResult Capture(const TerrainAsset &asset, const AutomationObject &arguments, Math::Vector3f translation, u64 revision);
    AutomationResult Validate(const TerrainAsset &asset, const AutomationObject &arguments, Math::Vector3f translation = {});
}