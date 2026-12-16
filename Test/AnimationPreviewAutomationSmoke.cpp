#include "Animation/AnimationEvent.h"
#include "AnimationPreviewSampleFixture.h"
#include "Animation/Clip.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "AnimationMeshBindingFixture.h"
#include "Automation/AutomationAnimationService.h"
#include "Automation/AutomationAnimationPreviewService.h"
#include "BuildPipeline/BuildAssetGraph.h"
#include "BuildPipeline/CookPipeline.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/MeshArtifact.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"

#include <cmath>
#include <iterator>
#include <map>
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

    void CookPublicProject(const std::filesystem::path &project_file, const std::filesystem::path &expected_tests)
    {
        namespace fs = std::filesystem;
        const auto project = fs::canonical(project_file);
        const auto allowed = fs::canonical(expected_tests / "m3");
        const auto relative = project.lexically_relative(allowed);
        Check(!relative.empty() && !relative.is_absolute() && *relative.begin() != ".." && project.extension() == L".ailuproject",
              "public project Cook reads only the explicitly owned M3 project");
        const auto asset_root = project.parent_path() / "Assets";
        const auto inventory = [&]()
        {
            std::map<fs::path, String> files;
            for (const auto &entry : fs::recursive_directory_iterator(asset_root))
            {
                if (entry.is_regular_file())
                {
                    const auto hash = Build::RuntimeSuiteReader::Sha256File(entry.path().wstring());
                    Check(hash.size() == 64u, "public project source inventory independently reads and hashes every file");
                    files.emplace(entry.path().lexically_relative(asset_root), hash);
                }
            }
            return files;
        };
        const auto before = inventory();
        const auto tree = fs::canonical(fs::path(__FILE__)).parent_path().parent_path();
        Build::BuildGraphRequest collect;
        collect._project_file_path = project.wstring();
        collect._profile_name = "windows_development";
        collect._engine_asset_root = (tree / "Engine/Res").wstring();
        collect._output_directory = (fs::current_path() / "public-project-graph").wstring();
        const auto graph = Build::BuildAssetGraphCollector::Collect(collect);
        Check(graph._success && !graph._nodes.empty(), "production BuildAssetGraph collects the actual public-MCP saved project closure");
        u32 clip_count = 0u, mesh_count = 0u, skeleton_count = 0u;
        for (const auto &node : graph._nodes)
        {
            clip_count += node._type.ends_with("::AnimationClip") ? 1u : 0u;
            mesh_count += node._type.ends_with("::SkeletonMesh") ? 1u : 0u;
            skeleton_count += node._type.ends_with("::SkeletonAsset") ? 1u : 0u;
        }
        Check(clip_count >= 4u && mesh_count >= 1u && skeleton_count >= 1u,
              "actual persisted workflow closure contains source/trimmed Clips, renderable SkeletonMesh and Skeleton");
        Build::CookRequest request;
        request._project_asset_root = asset_root.wstring();
        request._engine_asset_root = collect._engine_asset_root;
        request._project_library_root = (fs::current_path() / "public-cook-library").wstring();
        request._intermediate_root = (fs::current_path() / "public-cook-intermediate").wstring();
        request._platform = graph._profile._platform;
        request._configuration = graph._profile._configuration;
        auto &resources = AssetSystem::Get();
        auto sentinel = MakeRef<AnimationClip>();
        sentinel->Name("AnimationPreviewAutomationSmoke.CookCallerSentinel");
        sentinel->Duration(1.0f);
        sentinel->FrameCount(1u);
        sentinel->FrameRate(1.0f);
        sentinel->FrameDuration(1.0f);
        sentinel->IsLooping(false);
        sentinel->AddEvent({0.0f, 0x53434f50u, EAnimationEventKind::kGameplay});
        const Guid sentinel_guid = Save("CookCallerSentinel", sentinel);
        auto sentinel_demand = resources.Load<AnimationClip>(sentinel_guid);
        Check(sentinel_demand.IsResolved(), "registered caller sentinel owns residency demand before Cook");
        const auto snapshot_callers = [&]()
        {
            std::map<Guid, Ref<AnimationClip>> snapshots;
            for (const auto &entry : resources.GetAssetRegistry().QueryResident(AnimationClip::StaticType()))
                snapshots.emplace(entry._guid, resources.GetHandle<AnimationClip>(entry._guid).ResolveMutableSnapshot());
            return snapshots;
        };
        const auto callers_before = snapshot_callers();
        const auto catalog_size = resources.Database().Size();
        Check(callers_before.contains(sentinel_guid) && callers_before.at(sentinel_guid).get() == sentinel.get(),
              "caller Clip with a real HeapVector event is owned by its registered current snapshot");
        const auto cooked = Build::CookPipeline::Execute(graph, request);
        const auto callers_after = snapshot_callers();
        bool same_callers = callers_before.size() == callers_after.size() && resources.Database().Size() == catalog_size;
        for (const auto &[guid, clip] : callers_before)
        {
            const auto after = callers_after.find(guid);
            same_callers &= after != callers_after.end() && after->second.get() == clip.get() &&
                            !after->second.owner_before(clip) && !clip.owner_before(after->second);
        }
        Check(same_callers, "Cook preserves every registered caller Clip and shared owner without publishing raw parser Clips or changing Catalog");
        const auto sentinel_after = resources.GetHandle<AnimationClip>(sentinel_guid).ResolveMutableSnapshot();
        Check(sentinel_after != nullptr && sentinel_after.get() == sentinel.get() && !sentinel_after.owner_before(sentinel) &&
              !sentinel.owner_before(sentinel_after) && sentinel_after->Events().size() == 1u &&
              sentinel_after->Events().front()._event_id == 0x53434f50u,
              "the preexisting caller sentinel and its allocated event survive Cook under the same shared owner");
        const auto required_count = std::count_if(graph._nodes.begin(), graph._nodes.end(), [](const auto &node) { return node._package_required; });
        Check(cooked._success && cooked._records.size() == static_cast<size_t>(required_count),
              "production CookPipeline successfully processes every package-required node in the same actual public project closure");
        for (const auto &node : graph._nodes)
        {
            if (!node._type.ends_with("::AnimationClip"))
                continue;
            const auto record = std::find_if(cooked._records.begin(), cooked._records.end(), [&](const auto &item) { return item._guid == node._guid; });
            Check(record != cooked._records.end() && record->_is_cooked && record->_format == Build::ECookFormat::kAnimationPayload,
                  "each real public-workflow Clip emits typed cooked animation, never compatibility fallback");
        }
        const auto read_document = [](const WString &path, auto &document)
        {
            JsonArchive archive;
            archive.Load(path);
            Check(archive.IsLoaded() && document.GetType() != nullptr, "Cook identity oracle reads the real native document through its archive schema");
            for (const auto &property : document.GetType()->GetProperties())
                property.Deserialize(&document, archive);
        };
        u32 verified_mesh_count = 0u;
        for (const auto &node : graph._nodes)
        {
            if (!node._package_required || !node._type.ends_with("::SkeletonMesh"))
                continue;
            const auto record = std::find_if(cooked._records.begin(), cooked._records.end(), [&](const auto &item) { return item._guid == node._guid; });
            Check(record != cooked._records.end() && record->_is_cooked && record->_has_artifact_key &&
                  record->_format == Build::ECookFormat::kMeshPayload,
                  "each packaged SkeletonMesh emits an actual keyed typed Mesh payload without compatibility fallback");
            // The payload carries skin geometry; its Skeleton GUID remains in the real Mesh document and package closure.
            MeshAssetDocument mesh_document;
            read_document(record->_source_document_path, mesh_document);
            Check(Guid(mesh_document._header._guid) == node._guid && !mesh_document._skeleton.IsEmpty(),
                  "typed Mesh record retains the actual source-document identity and explicit Skeleton GUID");
            const auto skeleton_node = std::find_if(graph._nodes.begin(), graph._nodes.end(), [&](const auto &item)
            {
                return item._guid == mesh_document._skeleton && item._package_required && item._type.ends_with("::SkeletonAsset");
            });
            const auto skeleton_record = std::find_if(cooked._records.begin(), cooked._records.end(), [&](const auto &item)
            {
                return item._guid == mesh_document._skeleton && item._type.ends_with("::SkeletonAsset");
            });
            Check(skeleton_node != graph._nodes.end() && skeleton_record != cooked._records.end(),
                  "the exact Mesh Skeleton GUID resolves to both the packaged graph node and returned Skeleton payload");
            SkeletonAssetDocument skeleton_document;
            read_document(skeleton_record->_payload_path, skeleton_document);
            Check(Guid(skeleton_document._header._guid) == mesh_document._skeleton && !skeleton_document._joints.empty(),
                  "returned native Skeleton payload has the exact referenced GUID and a nonempty joint set");
            std::ifstream input(record->_payload_path, std::ios::binary);
            Check(input.is_open(), "typed Mesh oracle opens the actual returned payload path");
            const Vector<u8> payload((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            MeshArtifact artifact;
            Check(!input.bad() && DeserializeMeshArtifact(std::span<const u8>(payload.data(), payload.size()), record->_artifact_key, artifact),
                  "actual typed Mesh decodes through the production serializer using its returned artifact key");
            Check(artifact._is_skeleton && artifact._vertex_count > 0u && artifact._positions.size() == artifact._vertex_count &&
                  artifact._bone_indices.size() == artifact._vertex_count && artifact._bone_weights.size() == artifact._vertex_count,
                  "typed Mesh preserves skin identity and complete per-vertex positions, joint indices and weights");
            bool valid_skin = true;
            u32 weighted_vertices = 0u;
            for (u32 vertex = 0u; vertex < artifact._vertex_count; ++vertex)
            {
                f32 weight_sum = 0.0f;
                for (u32 influence = 0u; influence < 4u; ++influence)
                {
                    const f32 weight = artifact._bone_weights[vertex][influence];
                    valid_skin &= std::isfinite(weight) && weight >= 0.0f;
                    if (weight > 0.0f)
                        valid_skin &= artifact._bone_indices[vertex][influence] < skeleton_document._joints.size();
                    weight_sum += weight;
                }
                valid_skin &= std::isfinite(weight_sum);
                weighted_vertices += weight_sum > 0.0f ? 1u : 0u;
            }
            Check(valid_skin && weighted_vertices > 0u,
                  "real typed skin has finite nonnegative weights, active joint indices in the referenced Skeleton and nonempty weighted geometry");
            ++verified_mesh_count;
        }
        Check(verified_mesh_count > 0u, "the packaged closure actually exercises a typed SkeletonMesh payload and its referenced Skeleton");
        Check(inventory() == before, "collect/Cook leave all actual public project source asset bytes and file names unchanged");
        std::ofstream("report.json") << "{\"checks\":" << s_checks << ",\"failures\":0,\"clip_count\":" << clip_count <<
            ",\"mesh_count\":" << mesh_count << ",\"skeleton_count\":" << skeleton_count << "}";
    }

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
        auto &resources = AssetSystem::Get();
        const auto source = resources.GetHandle<AnimationClip>(assets._skeleton_clip).ResolveMutableSnapshot();
        const u64 source_revision = resources.Authoring().EditState(assets._skeleton_clip)._revision;
        const auto source_bytes = Ailu::Tests::AnimationPreviewFixture::ClipBytes(*source);
        const String target = "project://Runtime/PublicTrim.alasset";
        Body arguments{{"source_guid", Value(assets._skeleton_clip.ToString())}, {"expected_revision", Value(source_revision)},
            {"expected_snapshot_revision", Value(resources.GetHandle<Object>(assets._skeleton_clip).GetRevision())},
            {"start_seconds", Value(0.15f)}, {"end_seconds", Value(0.85f)}, {"target_uri", Value(target)}, {"loop", Value(false)}};
        EditorAutomationContext read_only = context;
        const auto read_grants = AutomationPermissionSet::ReadOnly();
        read_only._policy = &read_grants;
        Check(!registry.Invoke("animation.trim", read_only, arguments)._success && !resources.Database().Find(target),
              "public trim preserves trusted write permission gate");
        auto invalid = arguments;
        invalid["end_seconds"] = Value(0.1f);
        const auto count = resources.AssetNum();
        Check(!registry.Invoke("animation.trim", context, invalid)._success && !resources.Database().Find(target) && resources.AssetNum() == count,
              "invalid public trim range creates no asset/database residue");
        invalid = arguments;
        invalid["expected_snapshot_revision"] = Value(u64(999999u));
        const auto stale = registry.Invoke("animation.trim", context, invalid);
        Check(!stale._success && stale._error._code == "asset_revision_conflict" && !resources.Database().Find(target),
              "public trim rejects stale source provenance before creation");
        const auto created = registry.Invoke("animation.trim", context, arguments);
        Check(created._success && created._data.IsObject(), "public animation.trim creates an actual saved native asset");
        const auto trimmed_record = resources.Database().Find(target);
        const auto trimmed = resources.GetHandle<AnimationClip>(target).ResolveMutableSnapshot();
        Check(trimmed != nullptr && !resources.Authoring().EditState(trimmed_record->_guid).IsDirty() && trimmed != nullptr &&
              Near(trimmed->Duration(), 0.7f), "public trim result is a real clean persisted Clip");
        Check(resources.Authoring().EditState(assets._skeleton_clip)._revision == source_revision &&
              Ailu::Tests::AnimationPreviewFixture::ClipBytes(*source) == source_bytes,
              "public trim preserves the source edit revision and full native motion artifact bytes");
        Build::BuildAssetNode node;
        node._guid = trimmed_record->_guid;
        node._type = AssetTypeName(trimmed_record->_type);
        node._logical_path = resources.GetResSysPath(target).wstring();
        Vector<Build::BuildDiagnostic> diagnostics;
        Check(Build::BuildAssetGraphCollector::CollectDocumentReferences(node._logical_path, node, diagnostics) &&
              std::any_of(node._references.begin(), node._references.end(), [&](const auto &reference) { return reference._guid == assets._skeleton; }),
              "persisted trimmed Clip enters the existing BuildAssetGraph Skeleton dependency closure");
        const auto repeated = registry.Invoke("animation.trim", context, arguments);
        Check(!repeated._success && resources.GetHandle<AnimationClip>(target).ResolveMutableSnapshot() == trimmed, "public trim never overwrites an existing target");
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
        if (argc == 6 && Ailu::StringView(argv[1]) == "--cook-project")
        {
            const auto project = std::filesystem::absolute(argv[2]);
            const auto expected_tests = std::filesystem::absolute(argv[5]);
            char *root_args[] = {argv[0], argv[3], argv[4], argv[5]};
            Environment environment(CheckRoot(4, root_args));
            environment.Initialize();
            CookPublicProject(project, expected_tests);
            std::cout << "AnimationPreviewAutomationSmoke public-project-cook checks=" << s_checks << " result=PASS\n";
            return 0;
        }
        Environment environment(CheckRoot(argc, argv));
        environment.Initialize();
        {
            Assets assets;
            assets.Create();
            Ailu::Tests::AnimationPreviewFixture::PreviewChecks(assets);
            AdapterChecks(assets);
            Ailu::Tests::AnimationMeshBindingFixture::RunBindingChecks(assets);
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
