#include "Framework/Common/Window.h"
#include "Platform/WinWindow.h"

namespace Ailu
{

    Scope<Window> WindowFactory::Create(const String &title, u32 width, u32 height, u32 flags, const Path &icon_directory)
    {
        WindowProps prop(title, width, height);
        prop._flag = flags;
        prop._icon_directory = icon_directory;
#ifdef AL_PLATFORM_WINDOWS
        return MakeScope<WinWindow>(prop);
#else
        return nullptr;
#endif// AL_PLATFORM_WINDOWS

    }

}
