#pragma once
#ifndef __AUTOMATION_EDITOR_SERVICE_H__
#define __AUTOMATION_EDITOR_SERVICE_H__

#include "Automation/AutomationRegistry.h"

namespace Ailu
{
    namespace Editor
    {
        class ViewCaptureService;

        // Registers Editor host/UI methods (theme, content scale, Debug chrome, observe).
        // Kept out of EditorAutomationService so the core automation registry and
        // transport tests do not link EditorApp/UI implementation.
        void RegisterEditorAutomationMethods(EditorAutomationRegistry &registry, ViewCaptureService *view_capture);
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_EDITOR_SERVICE_H__
