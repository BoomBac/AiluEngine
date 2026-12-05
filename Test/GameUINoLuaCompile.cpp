#include "Framework/Script/ScriptUI.h"

#if AILU_ENABLE_LUA_SCRIPTING
#error GameUINoLuaCompile must compile the actual disabled scripting branches.
#endif

namespace Ailu
{
    // The target also compiles the real ScriptUI.cpp and its generated binding TU with Lua/sol2 includes removed.
    // This consumer keeps the public handle facade usable without importing Lua types into its API.
    void GameUINoLuaCompileProbe()
    {
        ScriptUIHud hud;
        const auto button = hud.FindButton("ActionButton");
        (void)button.IsValid();
        ScriptUIElement element;
        (void)element.IsValid();
        ScriptUIAnimation animation;
        (void)animation.IsPlaying();
        ScriptUIList list;
        (void)list.IsValid();
        ScriptUIListItem item;
        (void)item.IsValid();
    }
}
