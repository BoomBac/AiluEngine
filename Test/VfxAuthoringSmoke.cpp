#include "VfxMeshEditorSmoke.h"
#include "VfxTrailEditorSmoke.h"
#include "VfxParameterEditorSmoke.h"
#include "VfxChildEditorSmoke.h"
#include "VfxPackageSmoke.h"
#include "VfxSeedContractSmoke.h"
#include "VfxFileReloadSmoke.h"
#include "Framework/Common/ThreadPool.h"
#include "Input/InputActionAsset.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetRegistry.h"
#include "Assets/VfxAuthoring.h"
#include "Assets/ScriptAsset.h"
#include "Automation/AutomationAssetService.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationVfxService.h"
#include "Automation/AutomationWriteService.h"
#include "BuildPipeline/BuildAssetGraph.h"
#include "Common/Undo.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Material.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxCodec.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <unordered_set>

using namespace Ailu;
using namespace Ailu::Editor;
namespace fs = std::filesystem;

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    AutomationResult Invoke(EditorAutomationService &service, StringView method, AutomationObject arguments, const AutomationPermissionSet &policy)
    {
        AutomationRequest request;
        request._method = method;
        request._arguments = std::move(arguments);
        EditorAutomationContext context;
        context._request = &request._context;
        context._policy = &policy;
        context._registry = &service.Registry();
        return service.Registry().Invoke(method, context, request._arguments);
    }

    AutomationValue ParseJson(StringView json)
    {
        AutomationValue value;
        Require(AutomationJson::Read(json, value), "test JSON did not parse");
        return value;
    }

    u64 ReadUInt(const AutomationObject &object, const char *key)
    {
        const auto found = object.find(key);
        Require(found != object.end() && found->second.IsInt(), "inspection is missing numeric revision field");
        return found->second.AsUInt();
    }

    Guid ReadGuid(const AutomationObject &object)
    {
        const auto found = object.find("asset_guid");
        Require(found != object.end() && found->second.IsString(), "inspection is missing asset guid");
        return Guid(found->second.AsString());
    }

    AutomationObject PatchArgs(const Guid &guid, u64 revision, u64 snapshot_revision, const String &emitter_id, f32 rate, bool append_invalid = false,
                               const String &renderer_id = {})
    {
        AutomationObject set;
        set.emplace("op", AutomationValue("set"));
        set.emplace("emitter_id", AutomationValue(emitter_id));
        set.emplace("path", AutomationValue("emission.rate"));
        set.emplace("value", AutomationValue(rate));
        AutomationArray operations{AutomationValue(std::move(set))};
        if (!renderer_id.empty())
        {
            AutomationObject renderer_set;
            renderer_set.emplace("op", AutomationValue("set"));
            renderer_set.emplace("emitter_id", AutomationValue(emitter_id));
            renderer_set.emplace("renderer_id", AutomationValue(renderer_id));
            renderer_set.emplace("path", AutomationValue("blend"));
            renderer_set.emplace("value", AutomationValue("additive"));
            operations.emplace_back(AutomationValue(std::move(renderer_set)));
        }
        if (append_invalid)
        {
            AutomationObject invalid;
            invalid.emplace("op", AutomationValue("set"));
            invalid.emplace("emitter_id", AutomationValue(emitter_id));
            invalid.emplace("path", AutomationValue("runtime.particles"));
            invalid.emplace("value", AutomationValue(8));
            operations.emplace_back(AutomationValue(std::move(invalid)));
        }
        AutomationObject arguments;
        arguments.emplace("asset_guid", AutomationValue(guid.ToString()));
        arguments.emplace("expected_revision", AutomationValue(revision));
        arguments.emplace("expected_snapshot_revision", AutomationValue(snapshot_revision));
        arguments.emplace("operations", AutomationValue(std::move(operations)));
        return arguments;
    }
}// namespace

int main(int argc, char **argv)
{
    bool allocator_started = false, log_started = false, time_started = false, jobs_started = false, scene_started = false;
    auto cleanup = [&]()
    {
        EditorCommandManager::Get().Clear();
        if (ResourceMgr::TryGet() != nullptr)
        {
            ResourceMgr::Get().BeginShutdown();
            ResourceMgr::Get().Drain();
            ResourceMgr::Get().ReleaseRuntimeResources();
            ResourceMgr::Shutdown();
        }
        if (scene_started) SceneManagement::SceneMgr::Shutdown();
        Core::ThreadPool::Shutdown();
        if (jobs_started) JobSystem::Shutdown();
        if (time_started)
        {
            TimeMgr::Get().Finalize();
            TimeMgr::Shutdown();
        }
        if (allocator_started) Allocator::Shutdown();
        if (log_started) LogMgr::Shutdown();
    };
    try
    {
        const bool package_only = argc == 5 && StringView(argv[2]) == "--package-only";
        const bool children_only = argc == 3 && StringView(argv[2]) == "--children-only";
        const bool seed_only = argc == 3 && StringView(argv[2]) == "--seed-contract-only";
        const bool file_reload_only = argc == 3 && StringView(argv[2]) == "--file-reload-only";
        const bool parameters_only = argc == 3 && StringView(argv[2]) == "--parameters-only";
        const bool mesh_only = argc == 3 && StringView(argv[2]) == "--mesh-only";
        const bool trail_only = argc == 3 && StringView(argv[2]) == "--trail-only";
        if (argc != 2 && !mesh_only && !trail_only && !parameters_only && !children_only && !package_only && !seed_only && !file_reload_only)
            throw std::runtime_error("usage: VfxAuthoringSmoke <fresh-project-root> "
                                     "[--mesh-only|--trail-only|--parameters-only|--children-only|--seed-contract-only]"
                                     " or --file-reload-only or --package-only <suite-dir> <engine-res>");
        const fs::path root = fs::absolute(argv[1]);
        const fs::path package_suite = package_only ? fs::absolute(argv[3]) : fs::path{};
        const fs::path package_resources = package_only ? fs::absolute(argv[4]) : fs::path{};
        if (package_only)
            Ailu::Tests::VfxPackageSmoke::CheckFreshRoot(root);
        const fs::path engine_root = root / "Engine";
        fs::create_directories(engine_root);
        std::ofstream(engine_root / "assetdb.alasset") << "{\"assets\":[]}";
        fs::create_directories(root / "project" / "Assets");
        fs::create_directories(root / "project" / "Library");
        if (package_only)
            fs::current_path(root);
        Allocator::Init();
        allocator_started = true;
        LogMgr::Init();
        log_started = true;
        TimeMgr::Init();
        Enum::InitTypeInfo();
        Core::ThreadPool::Init(4u, "AssetSmokeBackground");
        JobSystem::Init(2u);
        jobs_started = true;
        Require(TimeMgr::Get().Initialize() == 0, "TimeMgr initialization failed");
        time_started = true;
        ResourceMgr::Init();
        ResourceMgrInitConfig config;
        config._engine_root = engine_root;
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        config._validate_builtin_roots = true;
        Require(ResourceMgr::Get().Initialize(config) == 0, "CPU-only ResourceMgr initialization failed");
        SceneManagement::SceneMgr::Init();
        scene_started = true;

        EditorAutomationService automation;
        automation.Initialize();
        AutomationContentService::Register(automation.Registry());
        AutomationAssetService::Register(automation.Registry());
        AutomationWriteService::Register(automation.Registry());
        AutomationVfxService::Register(automation.Registry());
        const auto all = AutomationPermissionSet::All();
        const auto read_only = AutomationPermissionSet::ReadOnly();
        if (package_only)
        {
            Ailu::Tests::VfxPackageSmoke::Run(root, package_suite, package_resources);
            cleanup();
            std::cout << "VfxPackageSmoke PASS CPU source-free; Player NOT_RUN\n";
            return 0;
        }
        if (file_reload_only)
        {
            const auto checks = Ailu::Tests::VfxFileReloadSmoke::RunRegistry(automation, root);
            std::ofstream(root / "VfxFileReloadSmoke-report.json", std::ios::binary)
                << AutomationJson::Write(AutomationValue(AutomationObject{{"result", AutomationValue("PASS")},
                    {"check_groups", AutomationValue(static_cast<u64>(checks.size()))}}));
            cleanup();
            std::cout << "VfxFileReloadSmoke PASS CPU dispatcher; actual Preview/input NOT_RUN\n";
            return 0;
        }
        if (seed_only)
        {
            const auto checks = Ailu::Tests::VfxSeedContractSmoke::RunRegistry(automation, root);
            std::ofstream(root / "VfxSeedContractSmoke-report.json", std::ios::binary)
                << AutomationJson::Write(AutomationValue(AutomationObject{{"result", AutomationValue("PASS")},
                    {"check_groups", AutomationValue(static_cast<u64>(checks.size()))}}));
            cleanup();
            std::cout << "VfxSeedContractSmoke PASS CPU shared-authoring; native UI input NOT_RUN\n";
            return 0;
        }
        if (children_only)
        {
            const auto checks = Ailu::Tests::VfxChildEditorSmoke::RunRegistry(automation, root);
            std::ofstream(root / "VfxChildAuthoringSmoke-report.json", std::ios::binary)
                    << AutomationJson::Write(AutomationValue(AutomationObject{{"result", AutomationValue("PASS")},
                            {"check_groups", AutomationValue(static_cast<u64>(checks.size()))}}));
            cleanup();
            std::cout << "VfxChildAuthoringSmoke PASS\n";
            return 0;
        }
        if (parameters_only)
        {
            const auto checks = Ailu::Tests::VfxParameterEditorSmoke::RunRegistry(automation, root);
            std::ofstream(root / "VfxParameterAuthoringSmoke-report.json", std::ios::binary)
                    << AutomationJson::Write(AutomationValue(AutomationObject{{"result", AutomationValue("PASS")},
                                                                              {"check_groups", AutomationValue(static_cast<u64>(checks.size()))}}));
            cleanup();
            std::cout << "VfxParameterAuthoringSmoke PASS\n";
            return 0;
        }
        if (trail_only)
        {
            const auto checks = Ailu::Tests::VfxTrailEditorSmoke::RunRegistry(automation, root);
            std::ofstream(root / "VfxTrailAuthoringSmoke-report.json", std::ios::binary)
                    << AutomationJson::Write(AutomationValue(AutomationObject{{"result", AutomationValue("PASS")},
                                                                              {"check_groups", AutomationValue(static_cast<u64>(checks.size()))}}));
            cleanup();
            std::cout << "VfxTrailAuthoringSmoke PASS\n";
            return 0;
        }
        if (mesh_only)
        {
            const auto checks = Ailu::Tests::VfxMeshEditorSmoke::RunRegistry(automation, root);
            std::ofstream(root / "VfxMeshAuthoringSmoke-report.json", std::ios::binary)
                    << AutomationJson::Write(AutomationValue(AutomationObject{{"result", AutomationValue("PASS")},
                                                                              {"check_groups", AutomationValue(static_cast<u64>(checks.size()))}}));
            cleanup();
            std::cout << "VfxMeshAuthoringSmoke PASS\n";
            return 0;
        }
        AutomationResult listed = Invoke(automation, "automation.list_methods", {}, read_only);
        Require(listed._success, "real automation.list_methods registry call failed");
        Require(automation.Registry().Contains("vfx.describe") && automation.Registry().Contains("vfx.validate") && automation.Registry().Contains("vfx.patch"),
                "VFX methods were not registered");

        AutomationValue body_value;
        const String body =
                R"json({"seed":7,"emitters":[{"name":"RegistrySmoke","backend":"cpu","space":"local","capacity":64,"duration":2,"loop":false,"emission":{"rate":0,"bursts":[]},"initialize":{"shape":{"type":"point"},"lifetime":2,"speed":1,"size":[1,1]},"update":{"gravity":[0,0,0],"drag":0},"renderers":[{"type":"billboard","blend":"alpha","sort":"back_to_front"}]},{"name":"RegistrySmokeSecond","backend":"cpu","space":"local","capacity":32,"duration":1,"emission":{"rate":0},"renderers":[{"type":"billboard"}]}]})json";
        Require(AutomationJson::Read(body, body_value) && body_value.IsObject(), "VFX fixture JSON did not parse");
        const auto material_fixture = ResourceMgr::Get().Authoring().Create("project://Vfx/CpuMaterial.alasset", MakeRef<Render::Material>(nullptr, "CpuMaterial"));
        Require(material_fixture._success, "could not register CPU-only material reference fixture");
        const String material_guid = material_fixture._guid.ToString();
        auto &first_emitter = body_value.Object().at("emitters").Array()[0].Object();
        first_emitter.at("renderers").Array()[0].Object().emplace("material_guid", AutomationValue(material_guid));
        first_emitter.at("update").Object().emplace("size_over_lifetime", ParseJson(R"json([{"t":0,"value":0.25},{"t":1,"value":1.5}])json"));
        first_emitter.at("update").Object().emplace("color_over_lifetime", ParseJson(R"json([{"t":0,"color":[3,1,0,1]},{"t":1,"color":[0,0,0,0]}])json"));
        AutomationObject create;
        create.emplace("kind", AutomationValue("vfx"));
        create.emplace("asset_path", AutomationValue("project://Vfx/RegistrySmoke.alasset"));
        create.emplace("vfx", std::move(body_value));
        AutomationResult created = Invoke(automation, "asset.create", std::move(create), all);
        Require(created._success && created._data.IsObject(), "asset.create did not create VFX through the real content service");
        const AutomationObject created_data = created._data.AsObject();
        const Guid guid = ReadGuid(created_data);
        AutomationResult inspected = Invoke(automation, "asset.inspect", {{"asset_guid", AutomationValue(guid.ToString())}}, read_only);
        Require(inspected._success && inspected._data.IsObject(), "asset.inspect did not route VFX through the real asset service");
        AutomationObject inspect = inspected._data.AsObject();
        const u64 initial_revision = ReadUInt(inspect, "revision");
        const u64 initial_snapshot = ReadUInt(inspect, "snapshot_revision");
        Require(inspect.at("vfx").AsObject().at("emitters").AsArray().size() == 2u, "asset.create did not preserve both emitters");
        const String emitter_id = inspect.at("vfx").AsObject().at("emitters").AsArray()[0].AsObject().at("id").AsString();
        const auto &renderers = inspect.at("vfx").AsObject().at("emitters").AsArray()[0].AsObject().at("renderers").AsArray();
        const String renderer_id = renderers[0].AsObject().at("id").AsString();
        AutomationResult readonly_create = Invoke(
                automation, "asset.create",
                {{"kind", AutomationValue("vfx")}, {"asset_path", AutomationValue("project://Vfx/ReadOnly.alasset")}, {"vfx", ParseJson(body)}}, read_only);
        Require(!readonly_create._success && readonly_create._error._code == AutomationErrors::kPermissionDenied, "read-only policy allowed asset.create");
        AutomationObject unknown_create;
        unknown_create.emplace("kind", AutomationValue("vfx"));
        unknown_create.emplace("asset_path", AutomationValue("project://Vfx/UnknownTopLevel.alasset"));
        unknown_create.emplace("vfx", ParseJson(body));
        unknown_create.emplace("source_path", AutomationValue("project://outside.lua"));
        AutomationResult rejected_top_level = Invoke(automation, "asset.create", std::move(unknown_create), all);
        Require(!rejected_top_level._success && !ResourceMgr::Get().Database().Find("project://Vfx/UnknownTopLevel.alasset"),
                "asset.create accepted an unrelated top-level source_path");
        AutomationResult readonly_save =
                Invoke(automation, "asset.save", {{"asset_guid", AutomationValue(guid.ToString())}, {"expected_revision", AutomationValue(initial_revision)}},
                       read_only);
        Require(!readonly_save._success && readonly_save._error._code == AutomationErrors::kPermissionDenied, "read-only policy allowed asset.save");
        AutomationResult bad_path =
                Invoke(automation, "asset.create",
                       {{"kind", AutomationValue("vfx")}, {"asset_path", AutomationValue("project://../Escape.alasset")}, {"vfx", ParseJson(body)}}, all);
        Require(!bad_path._success, "asset.create accepted a path outside project:// root");
        AutomationResult describe = Invoke(automation, "vfx.describe", {{"stage", AutomationValue("update")}}, read_only);
        Require(describe._success && describe._data.AsObject().at("filtered_fields").IsArray() &&
                        !describe._data.AsObject().at("filtered_fields").AsArray().empty() && describe._data.AsObject().contains("schema"),
                "vfx.describe did not filter the canonical schema by stage");
        const auto &templates = describe._data.AsObject().at("templates").AsArray();
        const Vector<String> template_names = VfxAuthoring::TemplateNames();
        Require(templates.size() == template_names.size() && templates.size() == 5u, "vfx.describe did not discover all shared templates");
        std::unordered_set<String> template_ids;
        for (size_t index = 0u; index < template_names.size(); ++index)
        {
            const auto &item = templates[index].AsObject();
            Require(item.at("name").AsString() == template_names[index], "GUI and Agent template names diverged");
            const auto validated = Invoke(automation, "vfx.validate", {{"vfx", item.at("vfx")}}, read_only);
            Require(validated._success, "discovered template failed production validation");
            VfxEffectDesc native_template;
            Require(VfxAuthoring::CreateTemplate(template_names[index], native_template), "shared GUI template was unavailable");
            VfxEffectDesc discovered_template;
            Require(DecodeVfxEffect(AutomationJson::Write(item.at("vfx")), discovered_template), "discovered template did not decode");
            Require(native_template._emitters.size() == discovered_template._emitters.size(), "native/discovered template emitter counts differ");
            for (size_t emitter_index = 0u; emitter_index < native_template._emitters.size(); ++emitter_index)
            {
                auto &emitter = native_template._emitters[emitter_index];
                const auto &discovered = discovered_template._emitters[emitter_index];
                Require(template_ids.insert(emitter._id.ToString()).second && template_ids.insert(discovered._id.ToString()).second,
                        "template reused an emitter ID across independent instances");
                Require(emitter._renderers.size() == discovered._renderers.size(), "native/discovered template renderer counts differ");
                emitter._id = discovered._id;
                for (size_t renderer_index = 0u; renderer_index < emitter._renderers.size(); ++renderer_index)
                {
                    auto &renderer = emitter._renderers[renderer_index];
                    const auto &discovered_renderer = discovered._renderers[renderer_index];
                    Require(template_ids.insert(renderer._id.ToString()).second && template_ids.insert(discovered_renderer._id.ToString()).second,
                            "template reused a renderer ID across independent instances");
                    renderer._id = discovered_renderer._id;
                }
            }
            Require(EncodeVfxEffect(native_template) == EncodeVfxEffect(discovered_template), "GUI and Agent templates differ beyond their fresh IDs");
        }
        VfxEffectDesc unchanged_template;
        const String unchanged_template_json = EncodeVfxEffect(unchanged_template);
        Require(!VfxAuthoring::CreateTemplate("unknown", unchanged_template) && EncodeVfxEffect(unchanged_template) == unchanged_template_json,
                "unknown template silently replaced a description");
        const auto explosion_created = Invoke(automation, "asset.create",
                                               {{"kind", AutomationValue("vfx")},
                                                {"asset_path", AutomationValue("project://Vfx/Templates/Explosion.alasset")},
                                                {"vfx", templates.back().AsObject().at("vfx")}}, all);
        Require(explosion_created._success && explosion_created._data.AsObject().at("vfx").AsObject().at("emitters").AsArray().size() == 3u,
                "discovered explosion body could not create a multi-emitter asset");
        AutomationValue invalid_backend;
        Require(AutomationJson::Read(body, invalid_backend), "fixture reparse failed");
        invalid_backend.Object().at("emitters").Array()[0].Object()["backend"] = AutomationValue("gpu");
        AutomationValue unknown_body = ParseJson(body);
        unknown_body.Object().emplace("unexpected", AutomationValue(true));
        AutomationResult rejected_unknown_body = Invoke(automation, "vfx.validate", {{"vfx", unknown_body}}, read_only);
        Require(!rejected_unknown_body._success && rejected_unknown_body._error._code == "unknown_field", "VFX codec accepted an unknown document field");
        AutomationResult rejected_backend = Invoke(automation, "vfx.validate", {{"vfx", invalid_backend}}, read_only);
        Require(!rejected_backend._success && rejected_backend._error._details.contains("diagnostics") &&
                        !rejected_backend._error._details.at("diagnostics").AsArray().empty() &&
                        rejected_backend._error._details.at("diagnostics").AsArray()[0].AsObject().contains("path"),
                "unsupported backend did not return path-addressed diagnostics");
        const auto wrong_type_asset = ResourceMgr::Get().Authoring().Create("project://Vfx/WrongType.alasset", MakeRef<InputActionAsset>("NotMaterial"));
        Require(wrong_type_asset._success, "could not register wrong-type reference fixture");
        AutomationValue wrong_reference;
        Require(AutomationJson::Read(body, wrong_reference), "fixture reparse failed");
        wrong_reference.Object()
                .at("emitters")
                .Array()[0]
                .Object()
                .at("renderers")
                .Array()[0]
                .Object()
                .emplace("material_guid", AutomationValue(wrong_type_asset._guid.ToString()));
        AutomationResult rejected_type = Invoke(automation, "vfx.validate", {{"vfx", wrong_reference}}, read_only);
        Require(!rejected_type._success && rejected_type._error._code == "asset_reference_invalid", "renderer accepted a registered asset of the wrong type");
        Require(AutomationVfxService::Inspect(guid)._success, "VFX inspection helper failed");

        AutomationResult denied =
                Invoke(automation, "vfx.patch", PatchArgs(guid, initial_revision, initial_snapshot, emitter_id, 60.0f, false, renderer_id), read_only);
        Require(!denied._success && denied._error._code == AutomationErrors::kPermissionDenied, "read-only policy allowed vfx.patch");
        const size_t command_count = EditorCommandManager::Get().UndoCount();
        AutomationResult dry_run =
                Invoke(automation, "vfx.validate", PatchArgs(guid, initial_revision, initial_snapshot, emitter_id, 60.0f, false, renderer_id), read_only);
        Require(dry_run._success && EditorCommandManager::Get().UndoCount() == command_count, "vfx.validate patch form mutated state");
        AutomationResult atomic_failure =
                Invoke(automation, "vfx.patch", PatchArgs(guid, initial_revision, initial_snapshot, emitter_id, 60.0f, true, renderer_id), all);
        AutomationObject negative_revision = PatchArgs(guid, initial_revision, initial_snapshot, emitter_id, 99.0f);
        negative_revision["expected_revision"] = AutomationValue(-1);
        AutomationResult rejected_negative = Invoke(automation, "vfx.patch", std::move(negative_revision), all);
        Require(!rejected_negative._success, "negative expected_revision was accepted");
        Require(!atomic_failure._success && EditorCommandManager::Get().UndoCount() == command_count, "invalid second patch operation was not atomic");

        auto target_handle = ResourceMgr::Get().GetAssetHandle<VfxAsset>(guid);
        Ref<const VfxAsset> old_snapshot = target_handle.Resolve();
        Require(old_snapshot != nullptr, "published VFX snapshot is unavailable");
        const String original_snapshot = EncodeVfxEffect(old_snapshot->GetDescription());
        auto publication_count = MakeRef<u32>(0u);
        const u64 publication_listener = ResourceMgr::Get().GetMutableAssetRegistry().AddPublishedListener(
                [target_handle, publication_count](const AssetPublishedEvent &event)
                {
                    if (event._asset._index == target_handle._index && event._asset._slot_generation == target_handle._slot_generation) ++*publication_count;
                });

        AutomationResult first =
                Invoke(automation, "vfx.patch", PatchArgs(guid, initial_revision, initial_snapshot, emitter_id, 60.0f, false, renderer_id), all);
        Require(first._success, "valid first VFX patch failed");
        Require(*publication_count == 1u && EditorCommandManager::Get().UndoCount() == command_count + 1u,
                "one atomic patch must publish once and create one undo entry");
        Require(target_handle.Resolve().get() != old_snapshot.get() && EncodeVfxEffect(old_snapshot->GetDescription()) == original_snapshot,
                "copy-on-edit modified an already published snapshot");
        AutomationObject first_state = first._data.AsObject();
        Require(first_state.contains("changed_paths") && first_state.contains("normalized_values") && first_state.contains("new_revision") &&
                        first_state.at("vfx")
                                        .AsObject()
                                        .at("emitters")
                                        .AsArray()[0]
                                        .AsObject()
                                        .at("renderers")
                                        .AsArray()[0]
                                        .AsObject()
                                        .at("blend")
                                        .AsString() == "additive",
                "renderer ID patch or structured changed paths/normalized values are missing");
        const u64 first_revision = ReadUInt(first_state, "revision");
        const u64 first_snapshot = ReadUInt(first_state, "snapshot_revision");
        AutomationResult second = Invoke(automation, "vfx.patch", PatchArgs(guid, first_revision, first_snapshot, emitter_id, 30.0f), all);
        Require(second._success, "valid second VFX patch failed");
        AutomationObject second_state = second._data.AsObject();
        Require(Invoke(automation, "editor.undo", {}, all)._success, "undo of second VFX patch failed");
        Require(Invoke(automation, "editor.undo", {}, all)._success, "undo of first VFX patch failed");
        Require(Invoke(automation, "editor.redo", {}, all)._success, "redo of first VFX patch failed");
        Require(Invoke(automation, "editor.redo", {}, all)._success, "redo of second VFX patch failed");
        Require(*publication_count == 6u, "two patches and four history operations must each publish exactly once");
        ResourceMgr::Get().GetMutableAssetRegistry().RemovePublishedListener(publication_listener);
        AutomationObject latest = Invoke(automation, "asset.inspect", {{"asset_guid", AutomationValue(guid.ToString())}}, read_only)._data.AsObject();
        const String saved_canonical_body = AutomationJson::Write(latest.at("vfx"));
        Require(latest.at("vfx").AsObject().at("emitters").AsArray()[0].AsObject().at("emission").AsObject().at("rate").AsFloat() == 30.0,
                "undo/redo stack did not restore the final VFX description");
        AutomationResult stale = Invoke(automation, "vfx.patch", PatchArgs(guid, initial_revision, initial_snapshot, emitter_id, 90.0f), all);
        Require(!stale._success, "stale editor/snapshot revisions were accepted");
        AutomationResult saved =
                Invoke(automation, "asset.save",
                       {{"asset_guid", AutomationValue(guid.ToString())}, {"expected_revision", AutomationValue(ReadUInt(latest, "revision"))}}, all);
        Require(saved._success, "asset.save did not persist the VFX asset");
        Require(ResourceMgr::Get().Database().Find(guid) && ResourceMgr::Get().ReloadAsset(guid), "VFX asset reload failed");
        AutomationResult reloaded = AutomationVfxService::Inspect(guid);
        Require(reloaded._success && AutomationJson::Write(reloaded._data.AsObject().at("vfx")) == saved_canonical_body,
                "canonical multi-emitter VFX body, stable IDs, or renderer data changed after save/reload");
        const auto &reloaded_emitter = reloaded._data.AsObject().at("vfx").AsObject().at("emitters").AsArray()[0].AsObject();
        Require(reloaded_emitter.at("renderers").AsArray()[0].AsObject().at("material_guid").AsString() == material_guid &&
                        reloaded_emitter.at("update").AsObject().at("size_over_lifetime").AsArray().size() == 2u &&
                        reloaded_emitter.at("update").AsObject().at("color_over_lifetime").AsArray().size() == 2u,
                "save/reload did not retain nontrivial curves, gradient or a registered material reference");
        AutomationResult stale_after_reload =
                Invoke(automation, "vfx.patch", PatchArgs(guid, ReadUInt(latest, "revision"), ReadUInt(latest, "snapshot_revision"), emitter_id, 99.0f), all);
        Require(!stale_after_reload._success, "pre-reload snapshot token was accepted after external reload");
        auto ApplyOperation = [&](AutomationObject operation)
        {
            const auto current = ResourceMgr::Get().Authoring().EditState(guid);
            const auto handle = ResourceMgr::Get().GetAssetHandle<VfxAsset>(guid);
            AutomationResult result = Invoke(automation, "vfx.patch",
                                             {{"asset_guid", AutomationValue(guid.ToString())},
                                              {"expected_revision", AutomationValue(current._revision)},
                                              {"expected_snapshot_revision", AutomationValue(handle.GetRevision())},
                                              {"operations", AutomationValue(AutomationArray{AutomationValue(std::move(operation))})}},
                                             all);
            if (!result._success)
                std::cerr << "collection operation failed: " << result._error._code << ": " << result._error._message << '\n';
            Require(result._success, "emitter/renderer collection operation failed through Registry");
            return result._data.AsObject();
        };
        AutomationObject collection_state = ApplyOperation({{"op", AutomationValue("duplicate_emitter")}, {"emitter_id", AutomationValue(emitter_id)}});
        const auto &duplicated_emitters = collection_state.at("vfx").AsObject().at("emitters").AsArray();
        Require(duplicated_emitters.size() == 3u, "duplicate_emitter did not append one emitter");
        const String duplicate_id = duplicated_emitters.back().AsObject().at("id").AsString();
        Require(duplicate_id != emitter_id, "duplicate emitter retained its source ID");
        collection_state =
                ApplyOperation({{"op", AutomationValue("reorder_emitter")}, {"emitter_id", AutomationValue(duplicate_id)}, {"index", AutomationValue(0)}});
        const auto &first_duplicate = collection_state.at("vfx").AsObject().at("emitters").AsArray()[0].AsObject();
        Require(first_duplicate.at("id").AsString() == duplicate_id, "reorder_emitter did not move by stable ID");
        const String duplicate_renderer = first_duplicate.at("renderers").AsArray()[0].AsObject().at("id").AsString();
        collection_state = ApplyOperation({{"op", AutomationValue("duplicate_renderer")},
                                           {"emitter_id", AutomationValue(duplicate_id)},
                                           {"renderer_id", AutomationValue(duplicate_renderer)}});
        const auto &duplicate_renderers = collection_state.at("vfx").AsObject().at("emitters").AsArray()[0].AsObject().at("renderers").AsArray();
        Require(duplicate_renderers.size() == 2u, "duplicate_renderer did not append one renderer");
        const String new_renderer = duplicate_renderers.back().AsObject().at("id").AsString();
        Require(new_renderer != duplicate_renderer, "duplicate renderer retained its source ID");
        collection_state = ApplyOperation({{"op", AutomationValue("reorder_renderer")},
                                           {"emitter_id", AutomationValue(duplicate_id)},
                                           {"renderer_id", AutomationValue(new_renderer)},
                                           {"index", AutomationValue(0)}});
        Require(collection_state.at("vfx").AsObject().at("emitters").AsArray()[0].AsObject().at("renderers").AsArray()[0].AsObject().at("id").AsString() ==
                        new_renderer,
                "reorder_renderer did not move by stable ID");
        collection_state = ApplyOperation({{"op", AutomationValue("remove_renderer")},
                                           {"emitter_id", AutomationValue(duplicate_id)},
                                           {"renderer_id", AutomationValue(duplicate_renderer)}});
        collection_state = ApplyOperation({{"op", AutomationValue("add_renderer")},
                                           {"emitter_id", AutomationValue(duplicate_id)},
                                           {"renderer", ParseJson(R"json({"type":"billboard","blend":"alpha"})json")}});
        Require(collection_state.at("vfx").AsObject().at("emitters").AsArray()[0].AsObject().at("renderers").AsArray().size() == 2u,
                "renderer remove/add operations did not preserve array size");
        collection_state = ApplyOperation({{"op", AutomationValue("remove_emitter")}, {"emitter_id", AutomationValue(duplicate_id)}});
        collection_state = ApplyOperation({{"op", AutomationValue("add_emitter")}, {"emitter", ParseJson(R"json({"name":"AddedEmitter"})json")}});
        Require(collection_state.at("vfx").AsObject().at("emitters").AsArray().size() == 3u, "add_emitter did not append one emitter");
        const String added_id = collection_state.at("vfx").AsObject().at("emitters").AsArray().back().AsObject().at("id").AsString();
        collection_state = ApplyOperation({{"op", AutomationValue("remove_emitter")}, {"emitter_id", AutomationValue(added_id)}});
        Require(AutomationJson::Write(collection_state.at("vfx")) == saved_canonical_body,
                "collection editing changed original emitter/renderer IDs, ordering or values");

        std::ifstream saved_document(root / "project" / "Assets" / "Vfx" / "RegistrySmoke.alasset", std::ios::binary);
        Require(saved_document.is_open(), "saved VFX document is missing");
        const String document_json((std::istreambuf_iterator<char>(saved_document)), std::istreambuf_iterator<char>());
        AutomationObject collector_document = ParseJson(document_json).AsObject();
        AutomationObject collector_header = collector_document.at("_header").AsObject();
        collector_header["_dependencies"] = AutomationValue(AutomationArray{});
        collector_document["_header"] = AutomationValue(std::move(collector_header));
        VfxEffectDesc collector_description = ResourceMgr::Get().GetRef<VfxAsset>(guid).get()->GetDescription();
        const Guid material_dependency = Guid::Generate(), texture_dependency = Guid::Generate();
        collector_description._emitters[0]._renderers[0]._material_guid = material_dependency;
        collector_description._emitters[0]._renderers[0]._texture_guid = texture_dependency;
        collector_document["_body"] = AutomationValue(EncodeVfxEffect(collector_description));
        const fs::path collector_path = root / "body-dependency-collector.alasset";
        {
            std::ofstream collector_file(collector_path, std::ios::binary);
            collector_file << AutomationJson::Write(AutomationValue(std::move(collector_document)));
            Require(collector_file.good(), "dependency collector fixture could not be saved");
        }
        Build::BuildAssetNode collected;
        // Production callers supply the typed manifest node before collecting document references.
        collected._guid = guid;
        collected._type = VfxAsset::StaticType()->FullName();
        collected._logical_path = collector_path.wstring();
        Vector<Build::BuildDiagnostic> collection_diagnostics;
        const bool collected_document = Build::BuildAssetGraphCollector::CollectDocumentReferences(collector_path.wstring(), collected, collection_diagnostics);
        if (!collected_document)
            for (const auto &diagnostic: collection_diagnostics) std::cerr << diagnostic._code << ": " << diagnostic._message << '\n';
        Require(collected_document, "VFX document dependency collection failed");
        bool found_material = false, found_texture = false;
        for (const auto &reference: collected._references)
        {
            found_material |= reference._guid == material_dependency;
            found_texture |= reference._guid == texture_dependency;
        }
        Require(collected._references.size() == 2u && found_material && found_texture,
                "build closure must independently collect material and texture body references even when Header dependencies are empty");

        AutomationResult observer_created =
                Invoke(automation, "asset.create",
                       {{"kind", AutomationValue("vfx")}, {"asset_path", AutomationValue("project://Vfx/Observer.alasset")}, {"vfx", ParseJson(body)}}, all);
        Require(observer_created._success, "publication observer fixture could not be created");
        const auto observer_state = observer_created._data.AsObject();
        const Guid observer_guid = ReadGuid(observer_state);
        const auto observer_handle = ResourceMgr::Get().GetAssetHandle<VfxAsset>(observer_guid);
        const String observer_emitter = observer_state.at("vfx").AsObject().at("emitters").AsArray()[0].AsObject().at("id").AsString();
        const u64 removal_listener = ResourceMgr::Get().GetMutableAssetRegistry().AddPublishedListener(
                [observer_handle, observer_guid](const AssetPublishedEvent &event)
                {
                    if (event._asset._index == observer_handle._index && event._asset._slot_generation == observer_handle._slot_generation)
                    {
                        // This listener deliberately removes its just-edited fixture; bypass the normal dirty/edit-pin protection explicitly.
                        ResourceMgr::Get().Unregister(observer_guid, true);
                    }
                });
        const size_t before_observer_patch = EditorCommandManager::Get().UndoCount();
        AutomationResult observer_patch = Invoke(
                automation, "vfx.patch",
                PatchArgs(observer_guid, ReadUInt(observer_state, "revision"), ReadUInt(observer_state, "snapshot_revision"), observer_emitter, 3.0f), all);
        ResourceMgr::Get().GetMutableAssetRegistry().RemovePublishedListener(removal_listener);
        Require(observer_patch._success && ResourceMgr::Get().Database().Find(observer_guid),
                "publication completes before listener-requested mutations run");
        ResourceMgr::Get().Tick(0.0f);
        Require(!ResourceMgr::Get().Database().Find(observer_guid) && !observer_handle.IsValid(),
                "listener-requested removal is applied at the next owner queue boundary");
        Require(!EditorCommandManager::Get().Undo()._success && EditorCommandManager::Get().UndoCount() == before_observer_patch + 1u,
                "a rejected undo after observer removal must retain its history entry");
        old_snapshot.reset();
        std::ofstream(root / "VfxAuthoringSmoke-report.json", std::ios::binary)
                << AutomationJson::Write(AutomationValue(AutomationObject{{"describe", describe._data}, {"inspect", reloaded._data}}));
        cleanup();
        std::cout << "VfxAuthoringSmoke PASS\n";
        return 0;
    }
    catch (const std::exception &exception)
    {
        std::cerr << "VfxAuthoringSmoke FAIL: " << exception.what() << '\n';
        cleanup();
        return 1;
    }
}