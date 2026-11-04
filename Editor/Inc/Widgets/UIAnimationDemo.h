#pragma once

#ifdef _DEBUG
#include "Framework/Core/String.h"

namespace Ailu::Editor
{
    void ShowUIAnimationDemo();
    bool RunUIAnimationDemoAction(const String &action);
}
#endif
