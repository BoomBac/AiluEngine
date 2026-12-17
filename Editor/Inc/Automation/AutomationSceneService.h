#pragma once
#ifndef __AUTOMATION_SCENE_SERVICE_H__
#define __AUTOMATION_SCENE_SERVICE_H__

#include "Automation/AutomationRegistry.h"

namespace Ailu
{
    namespace Editor
    {
        // Registers scene/editor tools:
        //   editor.get_state
        //   editor.get_scene_camera
        //   editor.set_scene_camera
        //   scene.query_entities
        //   scene.inspect_entity
        //   reflection.get_type_schema
        class AutomationSceneService final : public NonCopyable
        {
        public:
            static void Register(EditorAutomationRegistry &registry);
            static void RegisterGeometry(EditorAutomationRegistry &registry);

        private:
            static AutomationResult HandleGetState(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleGetSceneCamera(EditorAutomationContext &context,
                                                         const AutomationObject &arguments);
            static AutomationResult HandleSetSceneCamera(EditorAutomationContext &context,
                                                         const AutomationObject &arguments);
            static AutomationResult HandleQueryEntities(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleRaycast(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleInspectEntity(EditorAutomationContext &context, const AutomationObject &arguments);
            static AutomationResult HandleOpenScene(EditorAutomationContext &context, const AutomationObject &arguments);
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_SCENE_SERVICE_H__
