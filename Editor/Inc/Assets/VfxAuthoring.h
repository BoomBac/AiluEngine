#pragma once

#include "Assets/Asset.h"
#include "Automation/AutomationTypes.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxTypes.h"

namespace Ailu::Editor::VfxAuthoring
{
    struct Result
    {
        bool _success = false;
        String _code;
        String _message;
        String _normalized_json;
        Vector<String> _changed_paths;
        Vector<VfxDiagnostic> _diagnostics;
        u64 _new_revision = 0u;
        u64 _new_snapshot_revision = 0u;
    };

    Result Validate(StringView json);
    bool ValidateResourceReferences(const VfxEffectDesc &description, String &error);
    Result ApplyPatch(const VfxEffectDesc &source, const AutomationArray &operations);
    Result CommitPatch(Asset *asset, StringView patched_json, u64 expected_revision, u64 expected_snapshot_revision);
    bool ReadDescription(const Asset &asset, VfxEffectDesc &out, String &error);
    bool PublishDescription(Asset *asset, const VfxEffectDesc &description, u64 expected_revision, u64 expected_snapshot_revision, String &error);
}// namespace Ailu::Editor::VfxAuthoring
