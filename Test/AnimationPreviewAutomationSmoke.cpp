#include "AnimationPreviewSampleFixture.h"
#include "Automation/AutomationAnimationService.h"
#include "Automation/AutomationAnimationPreviewService.h"
#include "BuildPipeline/BuildAssetGraph.h"
#include "Common/Undo.h"

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    using namespace Ailu::Tests::AnimationRuntimeFixture;
    using Value = AutomationValue;
    using Body = AutomationObject;

    void AdapterChecks(const Assets &assets)
    {
        EditorAutomationRegistry registry;
        AutomationAnimationService::Register(registry);
        AutomationAnimationPreviewService previews;
        previews.Register(registry);
        const auto grants = AutomationPermissionSet::All();
        EditorAutomationContext context;
        context._policy = &grants;
        context._registry = &registry;
        auto &resources = ResourceMgr::Get();
        const Asset *source = resources.GetAsset(assets._skeleton_clip);
        const u64 source_revision = source->GetRevision();
        const auto source_bytes = Ailu::Tests::AnimationPreviewFixture::ClipBytes(*source->As<AnimationClip>());
        const String target = "project://Runtime/PublicTrim.alasset";
        Body arguments{{"source_guid", Value(assets._skeleton_clip.ToString())}, {"expected_revision", Value(source_revision)},
            {"expected_snapshot_revision", Value(resources.GetOrCreateAssetHandle<Object>(assets._skeleton_clip).GetRevision())},
            {"start_seconds", Value(0.15f)}, {"end_seconds", Value(0.85f)}, {"target_uri", Value(target)}, {"loop", Value(false)}};
        EditorAutomationContext read_only = context;
        const auto read_grants = AutomationPermissionSet::ReadOnly();
        read_only._policy = &read_grants;
        Check(!registry.Invoke("animation.trim", read_only, arguments)._success && resources.GetAsset(target) == nullptr,
              "public trim preserves trusted write permission gate");
        auto invalid = arguments;
        invalid["end_seconds"] = Value(0.1f);
        const auto count = resources.AssetNum();
        Check(!registry.Invoke("animation.trim", context, invalid)._success && resources.GetAsset(target) == nullptr && resources.AssetNum() == count,
              "invalid public trim range creates no asset/database residue");
        invalid = arguments;
        invalid["expected_snapshot_revision"] = Value(u64(999999u));
        const auto stale = registry.Invoke("animation.trim", context, invalid);
        Check(!stale._success && stale._error._code == "asset_revision_conflict" && resources.GetAsset(target) == nullptr,
              "public trim rejects stale source provenance before creation");
        const auto created = registry.Invoke("animation.trim", context, arguments);
        Check(created._success && created._data.IsObject(), "public animation.trim creates an actual saved native asset");
        Asset *trimmed = resources.GetAsset(target);
        Check(trimmed != nullptr && !trimmed->IsDirty() && trimmed->As<AnimationClip>() != nullptr &&
              Near(trimmed->As<AnimationClip>()->Duration(), 0.7f), "public trim result is a real clean persisted Clip");
        Check(source->GetRevision() == source_revision &&
              Ailu::Tests::AnimationPreviewFixture::ClipBytes(*source->As<AnimationClip>()) == source_bytes,
              "public trim preserves the source edit revision and full native motion artifact bytes");
        Build::BuildAssetNode node;
        node._guid = trimmed->GetGuid();
        node._type = trimmed->_asset_type->FullName();
        node._logical_path = resources.GetResSysPath(target).wstring();
        Vector<Build::BuildDiagnostic> diagnostics;
        Check(Build::BuildAssetGraphCollector::CollectDocumentReferences(node._logical_path, node, diagnostics) &&
              std::any_of(node._references.begin(), node._references.end(), [&](const auto &reference) { return reference._guid == assets._skeleton; }),
              "persisted trimmed Clip enters the existing BuildAssetGraph Skeleton dependency closure");
        const auto repeated = registry.Invoke("animation.trim", context, arguments);
        Check(!repeated._success && resources.GetAsset(target) == trimmed, "public trim never overwrites an existing target");
        for (const char *name : {"animation.preview", "animation.preview_status", "animation.preview_read", "animation.preview_cancel"})
        {
            const auto *description = registry.Find(name);
            Check(description != nullptr, "preview public capability is registered in the real registry");
        }
        Check(registry.Contains("animation.import"), "all-take animation import is registered as a public capability");
        Check(!registry.Invoke("animation.import", read_only, {})._success, "import preserves trusted write permission gate");
        const auto forbidden = registry.Invoke("animation.preview", read_only, {});
        Check(!forbidden._success, "preview resource creation is not authorized by read-only grants");
        Body preview_args{{"project_guid", Value(Guid::Generate().ToString())}, {"asset_guid", Value(assets._controller.ToString())},
            {"expected_revision", Value(0u)}, {"expected_snapshot_revision", Value(0u)},
            {"times", Value(AutomationArray{Value(0.0f)})}, {"units", Value("s")}, {"state", Value("Idle")}};
        for (const u64 overflow : {std::numeric_limits<u64>::max(), std::numeric_limits<u64>::max() - 1u})
        {
            preview_args["parameters"] = Value(AutomationArray{Value(Body{{"name", Value("Mode")}, {"type", Value("int")}, {"value", Value(overflow)}})});
            const auto rejected = registry.Invoke("animation.preview", context, preview_args);
            Check(!rejected._success && rejected._error._code == "invalid_argument",
                  "uint64max and max-minus-one cannot wrap into signed32 preview parameters");
        }
        preview_args["parameters"] = Value(AutomationArray{Value(Body{{"name", Value("Mode")}, {"type", Value("int")}, {"value", Value(i64(-1))}})});
        const auto valid_negative = registry.Invoke("animation.preview", context, preview_args);
        Check(!valid_negative._success && valid_negative._error._code == "main_thread_required",
              "valid signed-minus-one passes pure input parsing and reaches the real Editor owner requirement");
        const Guid request = Guid::Generate();
        const Body lookup{{"project_guid", Value(Guid::Generate().ToString())}, {"request_id", Value(request.ToString())}};
        const auto unavailable = registry.Invoke("animation.preview_status", context, lookup);
        Check(!unavailable._success && unavailable._error._code == "main_thread_required",
              "CPU adapter does not fabricate a GPU/Editor preview when no Editor owner exists");
        previews.Shutdown();
        const auto closed = registry.Invoke("animation.preview_status", context, lookup);
        Check(!closed._success && closed._error._code == "preview_closed", "shutdown invalidates the preview service before any further lookup");
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu::Tests::AnimationRuntimeFixture;
    std::cout << std::unitbuf;
    try
    {
        Environment environment(CheckRoot(argc, argv));
        environment.Initialize();
        {
            Assets assets;
            assets.Create();
            Ailu::Tests::AnimationPreviewFixture::PreviewChecks(assets);
            AdapterChecks(assets);
            Ailu::Tests::AnimationPreviewFixture::ImportedMeshPreflight();
        }
        std::ofstream("report.json") << "{\"checks\":" << s_checks << ",\"failures\":0}";
        std::cout << "AnimationPreviewAutomationSmoke checks=" << s_checks << " result=PASS\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "AnimationPreviewAutomationSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
