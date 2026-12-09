#pragma once

#include "Automation/AutomationRegistry.h"
#include "Terrain/TerrainAsset.h"

namespace Ailu::Editor
{
    // Editor-owned, main-thread tools. All edits use TerrainEditSession and the existing command manager.
    class AutomationTerrainService final : public NonCopyable
    {
    public:
        static void Register(EditorAutomationRegistry &registry);
        static void AddCreateSchema(AutomationSchema &schema);
        static AutomationResult PrepareCreate(const AutomationObject &arguments, Ref<TerrainAsset> &candidate);
        static AutomationResult Create(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Inspect(const Guid &guid, bool load_payload = true);
    };
}
