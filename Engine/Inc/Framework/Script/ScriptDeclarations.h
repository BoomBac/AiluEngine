#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"

namespace Ailu
{
    struct ScriptResourceDeclaration
    {
        String _name;
        String _asset_type;
        String _reference;
        u32 _line = 0u;
    };

    struct ScriptPropertyDeclaration
    {
        String _name;
        String _type_hint;
        String _asset_type;
        String _reference;
        String _default_value;
        String _string_default;
        u32 _line = 0u;
        bool _is_asset = false;
        bool _has_string_default = false;
    };

    struct ScriptDeclarationDiagnostic
    {
        String _code;
        String _message;
        u32 _line = 0u;
    };

    struct ScriptDeclarationAnalysis
    {
        Vector<ScriptPropertyDeclaration> _properties;
        Vector<ScriptResourceDeclaration> _resources;
        Vector<ScriptDeclarationDiagnostic> _diagnostics;
        bool _has_dynamic_resources = false;
    };

    // Recognizes supported explicit declarations and resource loader arguments without executing any Lua.
    // A resource type is its engine type suffix; _reference is a decoded literal URI/GUID, or empty for an unassigned typed property.
    AILU_API ScriptDeclarationAnalysis AnalyzeScriptDeclarations(StringView source);
}
