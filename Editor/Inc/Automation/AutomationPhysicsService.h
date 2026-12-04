#pragma once

#include "Automation/AutomationRegistry.h"

namespace Ailu::SceneManagement
{
    class Scene;
}

namespace Ailu::Editor
{
    struct AutomationTransaction;

    // Main-thread authoring adapter. Registration is owned by the Integration Agent.
    class AutomationPhysicsService final : public NonCopyable
    {
    public:
        static void Register(EditorAutomationRegistry &registry);
        static bool AffectsPhysics(StringView component_type);
        // Shared command/transaction integration hooks. Value validation only; never mutate/synchronize the Scene.
        static AutomationResult ValidateEntity(SceneManagement::Scene &scene, u64 entity);
        static AutomationResult ValidateTransaction(SceneManagement::Scene &scene, const AutomationTransaction &transaction,
                                                    const HashMap<String, AutomationValue> &temporary_results);

    private:
        static AutomationResult Inspect(EditorAutomationContext &context, const AutomationObject &arguments);
        static AutomationResult Fit(EditorAutomationContext &context, const AutomationObject &arguments, bool apply);
    };
}// namespace Ailu::Editor
