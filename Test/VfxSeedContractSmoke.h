#pragma once

#include "VfxMeshEditorSmoke.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include <limits>

namespace Ailu::Tests::VfxSeedContractSmoke
{
    using namespace VfxMeshEditorSmoke;

    inline Value Seed(Value seed)
    {
        return Value(Body{{"op", Value("set_effect_seed")}, {"seed", std::move(seed)}});
    }

    inline Body Arguments(const Guid &guid, const Body &state, Array operations)
    {
        return {{"asset_guid", Value(guid.ToString())}, {"expected_revision", state.at("revision")},
                {"expected_snapshot_revision", state.at("snapshot_revision")}, {"operations", Value(std::move(operations))}};
    }

    inline Vector<String> RunRegistry(Editor::EditorAutomationService &service, const std::filesystem::path &output)
    {
        auto &resources = AssetSystem::Get();
        auto &commands = Editor::EditorCommandManager::Get();
        const String uri = "project://Vfx/SeedContract.alasset";
        VfxEffectDesc initial;
        initial._seed = 7u;
        const Guid guid = Create(service, uri, initial);
        const auto original = resources.GetHandle<VfxAsset>(guid).Resolve();
        Require(original != nullptr, "seed fixture has an immutable source snapshot");
        const String before = Canonical(guid);
        const Body state = Inspect(service, guid);
        const auto history = commands.UndoCount();
        constexpr u64 kMaxSeed = std::numeric_limits<u64>::max();
        const Value max_operation = Json(R"json({"op":"set_effect_seed","seed":18446744073709551615})json");
        VfxEffectDesc maximum = initial;
        maximum._seed = kMaxSeed;
        const auto discovery = Invoke(service, "vfx.describe", {});
        Require(discovery._success && discovery._data.AsObject().at("patch_usage").AsObject().at("effect_seed_patchable").AsBool(),
                "public metadata exposes the same-asset seed operation");
        const auto validated = Invoke(service, "vfx.validate", Arguments(guid, state, {max_operation}));
        Require(validated._success && validated._data.AsObject().at("vfx").AsObject().at("seed").AsUInt() == kMaxSeed,
                "public validation preserves UINT64_MAX exactly");
        Require(Canonical(guid) == before && Inspect(service, guid).at("revision") == state.at("revision") && commands.UndoCount() == history,
                "seed validation never publishes or enters undo history");

        Value overflow;
        Require(!Editor::AutomationJson::Read(R"json({"op":"set_effect_seed","seed":18446744073709551616})json", overflow),
                "public JSON transport rejects seed integers above UINT64_MAX without rounding");
        Array invalid{Seed(Value(static_cast<i64>(-1))), Seed(Value(1.5)), Seed(Value(1.0)), Seed(Value("2")), Seed(Value(true)),
                      Value(Body{{"op", Value("set_effect_seed")}}),
                      Value(Body{{"op", Value("set_effect_seed")}, {"seed", Value(2u)}, {"path", Value("seed")}})};
        for (const Value &bad : invalid)
        {
            const auto failed = Invoke(service, "vfx.patch", Arguments(guid, state, {Seed(Value(9u)), bad}));
            const auto unchanged = Inspect(service, guid);
            Require(!failed._success && Canonical(guid) == before && unchanged.at("revision") == state.at("revision") &&
                            unchanged.at("snapshot_revision") == state.at("snapshot_revision") && commands.UndoCount() == history,
                    "invalid seed/unknown field after a valid operation rejects the complete batch atomically");
        }
        Require(Invoke(service, "vfx.patch", Arguments(guid, state, {max_operation}))._success, "seed operation publishes through public registry");
        const String max_json = EncodeVfxEffect(maximum);
        const Body after = Inspect(service, guid);
        Require(Canonical(guid) == max_json && after.at("vfx").AsObject().at("seed").AsUInt() == kMaxSeed &&
                        after.at("asset_guid").AsString() == guid.ToString() && after.at("path").AsString() == uri &&
                        commands.UndoCount() == history + 1u,
                "maximum seed changes one asset command while preserving GUID/path and exact canonical value");
        Require(original->GetDescription()._seed == initial._seed && EncodeVfxEffect(original->GetDescription()) == before &&
                        resources.GetHandle<VfxAsset>(guid).Resolve() != original,
                "seed publication leaves the old immutable snapshot unchanged");
        for (const char *token : {"revision", "snapshot_revision"})
        {
            Body stale = after;
            stale.at(token) = state.at(token);
            const auto rejected = Invoke(service, "vfx.patch", Arguments(guid, stale, {Seed(Value(2u))}));
            Require(!rejected._success && rejected._error._code == "asset_revision_conflict" && Canonical(guid) == max_json &&
                            commands.UndoCount() == history + 1u,
                    "each stale revision token independently prevents seed publication");
        }
        Require(commands.Undo()._success && Canonical(guid) == before, "seed operation Undo restores the prior description");
        Require(commands.Redo()._success && Canonical(guid) == max_json, "seed operation Redo restores the exact u64 description");
        Require(original->GetDescription()._seed == 7u, "Undo/Redo cannot mutate the retained source snapshot");

        // This is the shared full-draft CommitPatch used by GUI Apply, not a native UI input certification.
        Value draft = Json(Canonical(guid));
        draft.Object().at("seed") = Value(static_cast<u64>(42u));
        const auto expected = Editor::VfxAuthoring::ApplyPatch(maximum, {Seed(Value(42u))});
        Require(expected._success, "seed operation builds the expected canonical draft");
        const auto current = Inspect(service, guid);
        const auto gui_shaped = Editor::VfxAuthoring::CommitPatch(guid, Editor::AutomationJson::Write(draft),
            current.at("revision").AsUInt(), current.at("snapshot_revision").AsUInt());
        Require(gui_shaped._success && Canonical(guid) == expected._normalized_json,
                "full canonical GUI-shaped shared authoring and the seed opcode produce identical descriptions");
        const auto retained = resources.GetHandle<VfxAsset>(guid).Resolve();
        const auto save_state = Inspect(service, guid);
        Require(Invoke(service, "asset.save", {{"asset_guid", Value(guid.ToString())},
                    {"expected_revision", save_state.at("revision")}})._success, "seed changes save through the ordinary asset handler");
        Require(!resources.Authoring().EditState(guid).IsDirty() && resources.ReloadAsset(guid) && Canonical(guid) == expected._normalized_json,
                "saved seed reloads through the normal asset handler");
        const auto reloaded = Inspect(service, guid);
        Require(reloaded.at("asset_guid").AsString() == guid.ToString() && reloaded.at("path").AsString() == uri &&
                        retained->GetDescription()._seed == 42u && original->GetDescription()._seed == 7u,
                "save/reload preserves identity and all retained immutable snapshots");
        VfxEffectDesc cold_description;
        cold_description._seed = 31u;
        const String cold_uri = "project://Vfx/ColdSaveContract.alasset";
        const Guid cold_guid = Create(service, cold_uri, cold_description);
        const auto cold_snapshot = resources.GetHandle<VfxAsset>(cold_guid).Resolve();
        const auto cold_state = Inspect(service, cold_guid);
        const String cold_json = EncodeVfxEffect(cold_description);
        Require(cold_snapshot != nullptr && !resources.Authoring().EditState(cold_guid).IsDirty(),
                "cold-save fixture has a clean resident snapshot after CreateAndSave");
        resources.EvictUnused();
        Require(resources.GetHandle<VfxAsset>(cold_guid).ReadState()._state == EAssetLoadState::kUnloaded &&
                        resources.GetHandle<VfxAsset>(cold_guid).Resolve() == nullptr,
                "forced eviction actually clears the clean current even while an ordinary old Ref survives");
        Require(Invoke(service, "asset.save", {{"asset_guid", Value(cold_guid.ToString())},
                    {"expected_revision", cold_state.at("revision")}})._success && Canonical(cold_guid) == cold_json,
                "public asset.save restores a cold owner snapshot before the existing save transaction");
        const auto restored = Inspect(service, cold_guid);
        Require(restored.at("asset_guid").AsString() == cold_guid.ToString() && restored.at("path").AsString() == cold_uri &&
                        !resources.Authoring().EditState(cold_guid).IsDirty() && cold_snapshot->GetDescription()._seed == 31u,
                "cold save preserves identity, exact document and retained snapshot without creating dirty state");
        Require(Patch(service, cold_guid, {Seed(Value(32u))})._success, "dirty cold-save protection fixture publishes an unsaved seed");
        const auto dirty_snapshot = resources.GetHandle<VfxAsset>(cold_guid).Resolve();
        const auto dirty_state = Inspect(service, cold_guid);
        resources.EvictUnused();
        Require(resources.Authoring().EditState(cold_guid).IsDirty() && resources.GetHandle<VfxAsset>(cold_guid).Resolve() == dirty_snapshot,
                "forced eviction cannot retire the unsaved current");
        Require(Invoke(service, "asset.save", {{"asset_guid", Value(cold_guid.ToString())},
                    {"expected_revision", dirty_state.at("revision")}})._success &&
                        resources.GetHandle<VfxAsset>(cold_guid).Resolve() == dirty_snapshot && dirty_snapshot->GetDescription()._seed == 32u,
                "dirty save uses the current authored snapshot instead of loading the older disk seed");
        const Guid absent = Guid::Generate();
        const auto catalog_revision = resources.Database().Revision();
        const auto publication_epoch = resources.GetAssetRegistry().GetLifetime()->PublicationEpoch();
        const auto document_path = resources.Storage().ResolvePath(cold_uri);
        const auto write_time = std::filesystem::last_write_time(document_path);
        const auto missing = Invoke(service, "asset.save", {{"asset_guid", Value(absent.ToString())}, {"expected_revision", Value(0u)}});
        Require(!missing._success && missing._error._code == "asset_not_found" && !resources.Authoring().Save(absent) &&
                        !resources.GetHandle<Object>(absent).IsValid() && resources.Database().Revision() == catalog_revision &&
                        resources.GetAssetRegistry().GetLifetime()->PublicationEpoch() == publication_epoch &&
                        std::filesystem::last_write_time(document_path) == write_time,
                "unknown GUID fails before load/publication or filesystem writes");
        const Vector<String> checks = {"public seed discovery/validation", "strict u64 and atomic rejection", "same-asset UINT64_MAX publication",
            "old snapshot immutability", "independent stale tokens", "Undo/Redo", "full-draft/opcode canonical equivalence", "save/reload identity",
            "forced cold-current save", "dirty current preservation", "unknown GUID has no load/write side effects"};
        Array report_checks;
        for (const String &check : checks)
        {
            report_checks.emplace_back(Value(check));
        }
        std::ofstream(output / "seed-contract-details.json", std::ios::binary)
            << Editor::AutomationJson::Write(Value(Body{{"result", Value("PASS")}, {"asset_guid", Value(guid.ToString())}, {"path", Value(uri)},
                {"maximum_seed", Value(kMaxSeed)}, {"final_seed", Value(42u)}, {"checks", Value(std::move(report_checks))},
                {"scope", Value("CPU registry and GUI-shaped shared CommitPatch; no native UI input certification")}}));
        return checks;
    }
}
