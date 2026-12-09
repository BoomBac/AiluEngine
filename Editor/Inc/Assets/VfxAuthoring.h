#pragma once

#include "Assets/AssetEditor.h"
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

    // Pure public metadata for the shared patch parser; does not read assets or generate IDs.
    AutomationObject DescribePatchOperations();

    Vector<String> TemplateNames();
    // Creates a canonical CPU description with fresh emitter/renderer IDs; unknown names leave description unchanged.
    bool CreateTemplate(StringView name, VfxEffectDesc &description);

    Result Validate(StringView json);
    Result DiscardChanges(const Guid &guid, u64 expected_revision, u64 expected_snapshot_revision);
    bool ValidateResourceReferences(const VfxEffectDesc &description, String &error);
    bool ValidateResourceReferences(const VfxEffectDesc &description, String &error, const Guid &root_guid);
    Result ApplyPatch(const VfxEffectDesc &source, const AutomationArray &operations);
    Result CommitPatch(const Guid &guid, StringView patched_json, u64 expected_revision, u64 expected_snapshot_revision);
    bool ReadDescription(const Guid &guid, VfxEffectDesc &out, String &error);
    bool PublishDescription(const Guid &guid, const VfxEffectDesc &description, u64 expected_revision, u64 expected_snapshot_revision, String &error);
}// namespace Ailu::Editor::VfxAuthoring
