#pragma once
#ifndef __AUTOMATION_CONTENT_SERVICE_H__
#define __AUTOMATION_CONTENT_SERVICE_H__

#include "Automation/AutomationRegistry.h"

namespace Ailu
{
    namespace Editor
    {
        // Registers the structured 2D content authoring tools:
        //   asset.create       create a project asset document + optional script source
        //   asset.write_script replace a ScriptAsset source file with hash/compile guards
        //   game.recipe.preview validate a declarative GameRecipe and return a dry-run diff
        //   game.recipe.apply   create assets and apply the recipe as one undoable transaction
        class AutomationContentService final : public NonCopyable
        {
        public:
            static void Register(EditorAutomationRegistry &registry);

        private:
            static AutomationResult HandleAssetCreate(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleWriteScript(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleValidateScript(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleScriptStatus(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleRecipePreview(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleRecipeApply(EditorAutomationContext &context, const AutomationObject &arguments);
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_CONTENT_SERVICE_H__
