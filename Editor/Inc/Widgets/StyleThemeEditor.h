#pragma once
#include "Framework/Common/Path.h"

namespace Ailu
{
    namespace UI
    {
        struct UITheme;
    }
    namespace Editor
    {
        extern UI::UITheme g_editor_ui_theme;

        // Light/Dark use the B1 design resources.
        // Empty style path selects the canonical preset shell file.
        bool ApplyEditorTheme(const String &preset_id, const Path &style_path, const Path &ui_path);
        bool ApplyEditorThemePreset(const String &preset_id);
        bool ReloadActiveEditorTheme(const Path &changed_path);
        void InitializeEditorTheme();
        Path GetActiveUIThemePath();
        Path GetActiveEditorStylePath();
        Path GetDefaultUIThemePath();
        Path GetDefaultEditorStylePath();
        bool LoadUIThemeFromFile(const Path &path);
        bool SaveUIThemeToFile(const Path &path);
        bool LoadEditorStyleFromFile(const Path &path);
        bool SaveEditorStyleToFile(const Path &path);
        void ApplyUIThemeChanges();
        void ShowStyleThemeEditorWindow(bool *is_show);
    }
}
