#pragma once
#ifndef __AUTOMATION_SCENE_STREAMING_SERVICE_H__
#define __AUTOMATION_SCENE_STREAMING_SERVICE_H__

#include "Automation/AutomationRegistry.h"

namespace Ailu::Editor
{
    class AutomationSceneStreamingService final : public NonCopyable
    {
    public:
        static void Register(EditorAutomationRegistry &registry);
        static void Tick();
        static void Shutdown();
    };
}

#endif
