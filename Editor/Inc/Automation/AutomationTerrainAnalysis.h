#pragma once
#include "Automation/AutomationRegistry.h"
#include "Terrain/TerrainAuthoring.h"

namespace Ailu::Editor::TerrainAutomationAnalysis
{
    // Shared bounded geometry schema/parser. Arguments contain optional region; absent means all.
    AutomationParamDesc RegionSchema(const char *name = "region");
    bool ParseRegion(const AutomationObject &arguments, TerrainRegion &region, Math::Vector3f translation, String &error);
    void AddQuerySchema(AutomationSchema &schema);
    void AddCaptureSchema(AutomationSchema &schema);
    void AddValidateSchema(AutomationSchema &schema);
    // Caller retains one validated snapshot and resolves instance identity. Translation is zero for local requests.
    AutomationResult Query(const TerrainAsset &asset, const AutomationObject &arguments, Math::Vector3f translation);
    AutomationResult Capture(const TerrainAsset &asset, const AutomationObject &arguments, Math::Vector3f translation, u64 revision);
    AutomationResult Validate(const TerrainAsset &asset, const AutomationObject &arguments, Math::Vector3f translation = {});
}