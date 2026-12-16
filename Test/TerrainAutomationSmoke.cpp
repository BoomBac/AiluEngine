#include "Automation/AutomationAssetService.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Components/TerrainComponents.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationTerrainService.h"
#include "Automation/AutomationWriteService.h"
#include "Common/Undo.h"
#include "Objects/Type.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainEditSession.h"
#include "Terrain/TerrainQuery.h"
#include <Windows.h>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <format>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    namespace fs = std::filesystem;
    AutomationArray s_checks;
    AutomationArray s_transcript;

    void Require(bool condition, const String &message)
    {
        if (!condition)
            throw std::runtime_error(message);
        s_checks.emplace_back(message);
        std::cout << "PASS " << message << '\n';
    }

    void Write(const Path &path, StringView text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!stream.good())
            throw std::runtime_error("evidence write failed");
    }

    void Write(const Path &path, const AutomationValue &value)
    {
        Write(path, AutomationJson::Write(value));
    }

    AutomationObject JsonObject(StringView text)
    {
        AutomationValue value;
        if (!AutomationJson::Read(text, value) || !value.IsObject())
            throw std::runtime_error("fixture JSON did not parse");
        return value.AsObject();
    }

    AutomationResult Invoke(EditorAutomationService &service, StringView method, AutomationObject arguments, bool write = true,
                            const AutomationPermissionSet *host_policy = nullptr)
    {
        const auto policy = host_policy ? *host_policy : write ? AutomationPermissionSet::All() : AutomationPermissionSet::ReadOnly();
        AutomationRequestContext request;
        request._caller = "TerrainAutomationSmoke";
        EditorAutomationContext context{&request, &policy, &service.Registry()};
        auto result = service.Registry().Invoke(method, context, arguments);
        AutomationObject entry{{"method", AutomationValue(String(method))}, {"arguments", AutomationValue(std::move(arguments))},
            {"success", AutomationValue(result._success)}, {"data", result._data}, {"error_code", AutomationValue(result._error._code)},
            {"error_message", AutomationValue(result._error._message)}};
        s_transcript.emplace_back(std::move(entry));
        return result;
    }

    AutomationObject Ok(EditorAutomationService &service, StringView method, AutomationObject arguments, bool write = true)
    {
        auto result = Invoke(service, method, std::move(arguments), write);
        if (!result._success || !result._data.IsObject())
            throw std::runtime_error(String(method) + ": " + result._error._code + ": " + result._error._message);
        return result._data.AsObject();
    }

    AutomationObject Target(const Guid &guid)
    {
        return {{"asset_guid", AutomationValue(guid.ToString())}};
    }

    AutomationObject Edit(const Guid &guid, const String &revision, const char *op, f32 height)
    {
        AutomationObject operation{{"id", AutomationValue(Guid::Generate().ToString())}, {"op", AutomationValue(op)}, {"height", AutomationValue(height)}};
        return {{"asset_guid", AutomationValue(guid.ToString())}, {"expected_revision", AutomationValue(revision)},
            {"operations", AutomationValue(AutomationArray{AutomationValue(std::move(operation))})}};
    }

    void StartResources(const Path &root)
    {
        AssetSystem::Init();
        AssetSystemInitConfig config;
        config._engine_root = root / "EngineRes";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU-only AssetSystem without window or graphics device");
    }

    void StopResources()
    {
        if (auto *resources = AssetSystem::TryGet())
        {
            resources->BeginShutdown();
            resources->Drain();
            resources->ReleaseRuntimeResources();
            AssetSystem::Shutdown();
        }
    }

    void CheckGameRecipe(EditorAutomationService &service, const Path &root)
    {
        auto scene = MakeRef<SceneManagement::Scene>("TerrainRecipeCpu", false);
        scene->SetAssetGuid(Guid::Generate());
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
        struct TemporarySceneGuard
        {
            ~TemporarySceneGuard()
            {
                EditorCommandManager::Get().Clear();
                SceneManagement::SceneMgr::Get().CloseTemporaryScene();
            }
        } temporary_scene_guard;
        const auto standalone = Ok(service, "scene.create_entity", {{"name", AutomationValue("StandaloneReturnGuid")}});
        const Guid created_entity(standalone.at("entity_guid").AsString());
        auto *active_scene = SceneManagement::SceneMgr::Get().ActiveScene();
        Require(active_scene && standalone.at("scene_guid").AsString() == active_scene->AssetGuid().ToString() &&
                active_scene->IsValidEntity(active_scene->FindEntity(created_entity)), "standalone scene.create_entity returns its actual stable GUID");
        Require(Invoke(service, "editor.undo", {})._success && active_scene->IsEntityPendingDelete(active_scene->FindEntity(created_entity)) &&
                EditorCommandManager::Get().CanRedo(), "standalone create GUID forwarding retains existing Undo and owner-queued deletion");

        auto recipe = JsonObject(R"({"id":"terrain_cpu_recipe","version":1,"assets":[{"id":"land","kind":"terrain",
            "path":"project://Terrain/Recipe.alasset","terrain":{"size_x":128,"size_z":128,"height_resolution_x":129,
            "height_resolution_z":129,"base_height":1}}],"entities":[{"id":"land_entity","name":"Terrain Recipe CPU",
            "components":{"Ailu.ECS.TerrainComponent":{"_terrain_guid":"$land"}}}]})");
        auto &resources = AssetSystem::Get();
        const auto start_count = resources.Database().Size();
        const auto start_entities = scene->EntityNum();
        const auto start_revision = scene->EditRevision();
        const auto preview = Ok(service, "game.recipe.preview", {{"recipe", AutomationValue(recipe)}}, false);
        Require(preview.at("valid").AsBool() && resources.Database().Size() == start_count && scene->EntityNum() == start_entities &&
                scene->EditRevision() == start_revision && !fs::exists(root / "project/Assets/Terrain/Recipe.alasset"),
                "GameRecipe Terrain preview has no catalog, scene or manifest write");
        const auto applied = Ok(service, "game.recipe.apply", {{"recipe", AutomationValue(recipe)}});
        Require(applied.at("valid").AsBool(), "GameRecipe creates Terrain asset and entity through existing transaction");
        const auto terrain = resources.Database().Find("project://Terrain/Recipe.alasset");
        Require(terrain.has_value(), "GameRecipe registers its created terrain asset");
        const Guid entity_guid(applied.at("entities").AsArray()[0].AsObject().at("entity_guid").AsString());
        const auto entity = scene->FindEntity(entity_guid);
        const auto *component = scene->GetRegister().GetComponent<ECS::TerrainComponent>(entity);
        Require(component && component->_terrain.GetGuid() == terrain->_guid && component->_terrain.Resolve(),
                "GameRecipe TerrainComponent stable GUID resolves immediately without save/reload");
        // A disabled optional consumer has no work to do; its check must not claim a GPU/physics pass in CPU-only mode.
        auto *disabled_fixture = scene->GetRegister().GetComponent<ECS::TerrainComponent>(entity);
        disabled_fixture->_visible = false;
        disabled_fixture->_enable_collision = false;
        const auto not_required = Ok(service, "terrain.validate", {{"asset_guid", AutomationValue(terrain->_guid.ToString())},
            {"scene_guid", AutomationValue(scene->AssetGuid().ToString())}, {"entity_guid", AutomationValue(entity_guid.ToString())},
            {"checks", AutomationValue(AutomationArray{AutomationValue("render_ready"), AutomationValue("terrain_collision_ready")})}}, false);
        for (const auto &check : not_required.at("checks").AsArray())
            Require(check.AsObject().at("status").AsString() == "not_required", "disabled CPU consumer check preserves not_required instead of pass");
        disabled_fixture->_visible = true;
        disabled_fixture->_enable_collision = true;
        const auto handle = resources.GetHandle<TerrainAsset>(terrain->_guid);
        const auto terrain_revision = handle.GetRevision();
        const auto terrain_hash = TerrainContentHash(handle.Resolve()->GetData());
        const auto entity_count = scene->EntityNum();
        const auto repeated = Ok(service, "game.recipe.apply", {{"recipe", AutomationValue(recipe)}});
        Require(repeated.at("entities").AsArray()[0].AsObject().at("entity_guid").AsString() == entity_guid.ToString() &&
                resources.Database().Size() == start_count + 1u && scene->EntityNum() == entity_count && handle.GetRevision() == terrain_revision,
                "exact GameRecipe terrain reuse preserves asset and entity identity and content revision");
        auto conflict_recipe = JsonObject(AutomationJson::Write(AutomationValue(recipe)));
        conflict_recipe.at("assets").Array()[0].Object().at("terrain").Object()["base_height"] = AutomationValue(9.0f);
        const auto conflict = Invoke(service, "game.recipe.apply", {{"recipe", AutomationValue(conflict_recipe)}});
        Require(!conflict._success && handle.GetRevision() == terrain_revision && TerrainContentHash(handle.Resolve()->GetData()) == terrain_hash &&
                scene->EntityNum() == entity_count, "GameRecipe different Terrain creation content conflicts without overwrite");
        auto rollback_recipe = JsonObject(R"({"id":"terrain_cpu_rollback","version":1,"assets":[{"id":"rollback","kind":"terrain",
            "path":"project://Terrain/Rollback.alasset","terrain":{"size_x":128,"size_z":128,"height_resolution_x":129,
            "height_resolution_z":129}}],"entities":[{"id":"rollback_entity","name":"Terrain Rollback CPU",
            "components":{"Ailu.ECS.TerrainComponent":{"_terrain_guid":"$rollback"}}}]})");
        const auto before_rollback_entities = scene->EntityNum();
        const auto before_rollback_revision = scene->EditRevision();
        const auto rollback = Invoke(service, "game.recipe.apply", {{"recipe", AutomationValue(rollback_recipe)},
            {"expected_scene_revision", AutomationValue(before_rollback_revision + 99u)}});
        Require(!rollback._success && rollback._error._details.at("failed_stage").AsString() == "entity_transaction" &&
                rollback._error._details.at("rollback_failures").AsArray().empty() && resources.Database().Size() == start_count + 1u &&
                !resources.Database().Find("project://Terrain/Rollback.alasset") && !fs::exists(root / "project/Assets/Terrain/Rollback.alasset") &&
                scene->EntityNum() == before_rollback_entities && scene->EditRevision() == before_rollback_revision,
                "failed GameRecipe entity transaction reports stage and rolls back newly created terrain asset without scene changes");
        bool rollback_sidecar = false;
        for (const auto &entry : fs::directory_iterator(root / "project/Assets/Terrain"))
        {
            if (entry.path().filename().string().starts_with("Rollback.alasset."))
                rollback_sidecar = true;
        }
        Require(!rollback_sidecar, "GameRecipe rollback removes only its newly created native sidecar");
        auto keep_recipe = JsonObject(AutomationJson::Write(AutomationValue(rollback_recipe)));
        keep_recipe["id"] = AutomationValue("terrain_cpu_keep_sidecar");
        auto &keep_spec = keep_recipe.at("assets").Array()[0].Object();
        keep_spec["path"] = AutomationValue("project://Terrain/KeepSidecar.alasset");
        Ref<TerrainAsset> candidate;
        const auto prepared = AutomationTerrainService::PrepareCreate({{"asset_path", keep_spec.at("path")},
            {"kind", AutomationValue("terrain")}, {"terrain", keep_spec.at("terrain")}}, candidate);
        Require(prepared._success && candidate, "prepare exact candidate for preexisting sidecar rollback oracle");
        Vector<u8> payload;
        String error;
        Require(SerializeTerrainPayload(candidate->GetData(), payload, &error), "encode candidate sidecar using production codec");
        const auto keep_path = root / "project/Assets/Terrain" /
            ("KeepSidecar.alasset." + std::format("{:016x}", TerrainPayloadHash(payload)) + ".alterrain");
        Write(keep_path, StringView(reinterpret_cast<const char *>(payload.data()), payload.size()));
        const auto kept_rollback = Invoke(service, "game.recipe.apply", {{"recipe", AutomationValue(keep_recipe)},
            {"expected_scene_revision", AutomationValue(scene->EditRevision() + 99u)}});
        Require(!kept_rollback._success && fs::exists(keep_path) && !resources.Database().Find("project://Terrain/KeepSidecar.alasset") &&
                !fs::exists(root / "project/Assets/Terrain/KeepSidecar.alasset"), "GameRecipe rollback preserves preexisting identical immutable sidecar");
        std::ifstream kept_stream(keep_path, std::ios::binary);
        const Vector<u8> kept_bytes((std::istreambuf_iterator<char>(kept_stream)), std::istreambuf_iterator<char>());
        Require(kept_bytes == payload, "preexisting sidecar is byte-exact after failed GameRecipe apply");
        Write(root / "recipe-rollback.json", AutomationValue(AutomationObject{{"new_sidecar_rollback", AutomationValue(rollback._error._details)},
            {"preexisting_sidecar_rollback", AutomationValue(kept_rollback._error._details)}}));
    }

    void CheckNumericOracles(EditorAutomationService &service, const Path &root)
    {
        TerrainData saddle;
        String error;
        Require(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 0.0f, saddle, &error), "build independent saddle query fixture");
        for (u32 z = 0u; z < 129u; ++z)
        {
            for (u32 x = 0u; x < 129u; ++x)
                saddle._heights[static_cast<size_t>(z) * 129u + x] = (static_cast<f32>(x) - 64.0f) * (static_cast<f32>(z) - 64.0f) * 0.01f;
        }
        auto object = MakeRef<TerrainAsset>("SaddleOracle");
        Require(object->SetData(saddle, &error), "seal independent saddle source");
        const auto created = AssetSystem::Get().Authoring().CreateAndSave("project://Terrain/Saddle.alasset", object);
        Require(created._success, "persist saddle fixture via production asset owner");
        auto args = Target(created._guid);
        args["kind"] = AutomationValue("sample");
        args["points"] = AutomationValue(AutomationArray{AutomationValue(JsonObject(R"({"x":75.25,"z":83.75})")),
            AutomationValue(JsonObject(R"({"x":75.75,"z":83.25})"))});
        const auto result = Ok(service, "terrain.query", args, false);
        const auto &samples = result.at("samples").AsArray();
        // Source-cell h00=2.09, h01=2.20, h10=2.28, h11=2.40. Compute the h00-h11 triangle planes independently.
        const f64 first_height = 2.09 + 0.75 * (2.20 - 2.09) + 0.25 * (2.40 - 2.20);
        const f64 second_height = 2.09 + 0.75 * (2.28 - 2.09) + 0.25 * (2.40 - 2.28);
        const f64 first_slope = std::atan(std::sqrt(0.20 * 0.20 + 0.11 * 0.11)) * 180.0 / 3.14159265358979323846;
        const f64 second_slope = std::atan(std::sqrt(0.19 * 0.19 + 0.12 * 0.12)) * 180.0 / 3.14159265358979323846;
        Require(samples.size() == 2u && std::abs(samples[0].AsObject().at("height").AsFloat() - first_height) < 1e-5 &&
                std::abs(samples[1].AsObject().at("height").AsFloat() - second_height) < 1e-5,
                "saddle queries follow canonical triangle planes rather than bilinear interpolation");
        Require(std::abs(samples[0].AsObject().at("slope_deg").AsFloat() - first_slope) < 1e-3 &&
                std::abs(samples[1].AsObject().at("slope_deg").AsFloat() - second_slope) < 1e-3,
                "saddle geometric slope matches independent analytic triangle normals");
        args["kind"] = AutomationValue("raycast");
        args.erase("points");
        args["origin"] = AutomationValue(JsonObject(R"({"x":75.25,"y":100,"z":83.75})"));
        args["direction"] = AutomationValue(JsonObject(R"({"x":0,"y":-2,"z":0})"));
        args["max_distance"] = AutomationValue(200.0f);
        const auto hit = Ok(service, "terrain.query", args, false);
        Require(hit.at("hit").AsBool() && std::abs(hit.at("height").AsFloat() - first_height) < 1e-5 &&
                std::abs(hit.at("distance_m").AsFloat() - (100.0 - first_height)) < 1e-4,
                "downward saddle ray normalizes direction and agrees with independent source-triangle height and meter distance");
        Write(root / "saddle-oracle.json", AutomationValue(AutomationObject{{"source", AutomationValue("h=(x-64)*(z-64)*0.01")},
            {"triangle_height_a", AutomationValue(first_height)}, {"triangle_height_b", AutomationValue(second_height)},
            {"slope_deg_a", AutomationValue(first_slope)}, {"slope_deg_b", AutomationValue(second_slope)},
            {"samples", AutomationValue(samples)}, {"raycast", AutomationValue(hit)}}));
        TerrainData half_flat;
        Require(CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, 0.0f, half_flat, &error), "build known half-plane flat-region fixture");
        for (u32 z = 0u; z < 129u; ++z)
        {
            for (u32 x = 65u; x < 129u; ++x)
                half_flat._heights[static_cast<size_t>(z) * 129u + x] = static_cast<f32>(x - 64u) * 2.0f;
        }
        auto half_object = MakeRef<TerrainAsset>("KnownFlatOracle");
        Require(half_object->SetData(half_flat, &error), "seal known flat-region source");
        const auto half_created = AssetSystem::Get().Authoring().CreateAndSave("project://Terrain/KnownFlat.alasset", half_object);
        Require(half_created._success, "persist known flat-region fixture");
        auto flat_args = Target(half_created._guid);
        flat_args["kind"] = AutomationValue("find_flat_regions");
        flat_args["sample_step_m"] = AutomationValue(4.0f);
        flat_args["min_area_m2"] = AutomationValue(7000.0f);
        flat_args["max_slope_deg"] = AutomationValue(0.01f);
        const auto flat_result = Ok(service, "terrain.query", flat_args, false);
        const auto &flat_regions = flat_result.at("results").AsArray();
        Require(flat_regions.size() == 1u, "four-connected analysis finds one known large flat half-plane");
        const auto &flat_region = flat_regions[0].AsObject();
        Require(flat_region.at("area_m2").AsFloat() >= 7000.0 && flat_region.at("area_m2").AsFloat() <= 8192.0 &&
                flat_region.at("bounds").AsObject().at("max_x").AsFloat() <= 64.0 &&
                flat_region.at("max_slope_deg").AsFloat() <= 0.01 && flat_region.at("coarse_candidate").AsBool(),
                "flat-region area/bounds exclude steep half and explicitly remain coarse candidates");
        const auto repeated_flat = Ok(service, "terrain.query", flat_args, false);
        Require(AutomationValue(flat_result.at("results").AsArray()) == AutomationValue(repeated_flat.at("results").AsArray()),
                "flat-region sort and representative cell reproduce on identical snapshot");
        Write(root / "known-flat-oracle.json", AutomationValue(flat_result));
        auto too_many = Target(created._guid);
        too_many["kind"] = AutomationValue("sample");
        AutomationArray points;
        points.resize(4097u, AutomationValue(JsonObject(R"({"x":0,"z":0})")));
        too_many["points"] = AutomationValue(std::move(points));
        const auto rejected = Invoke(service, "terrain.query", too_many, false);
        Require(!rejected._success && (rejected._error._code == "budget_exceeded" || rejected._error._code == "invalid_argument"),
                "sample count over 4096 rejects request with bounded error");
    }

    void CheckAuthoring(EditorAutomationService &service, const Path &root)
    {
        const auto listed = Ok(service, "automation.list_methods", {}, false);
        Write(root / "registry-discovery.json", AutomationValue(listed));
        for (const auto *name : {"terrain.describe", "terrain.query", "terrain.preview", "terrain.apply", "terrain.checkpoint",
                                 "terrain.capture", "terrain.validate"})
        {
            const auto *desc = service.Registry().Find(name);
            Require(desc != nullptr && desc->_version == 1u, String(name) + " discoverable version 1");
            Require(!desc->_input_schema._params.empty() && !desc->_output_schema._params.empty(), String(name) + " declares typed input and output schemas");
        }
        Require(service.Registry().Find("terrain.apply")->_permission == EAutomationPermission::kSafeWrite &&
                service.Registry().Find("terrain.apply")->_run_mode == EAutomationRunMode::kEdit, "apply declares safe-write and Edit mode");
        Require(service.Registry().Find("terrain.preview")->_permission == EAutomationPermission::kReadOnly, "preview declares read-only");
        Require(service.Registry().Find("terrain.checkpoint")->_permission == EAutomationPermission::kDestructiveWrite &&
                service.Registry().Find("terrain.checkpoint")->_run_mode == EAutomationRunMode::kEdit,
                "Recipe checkpoint requires explicit destructive-write grant in Edit mode");
        auto create = JsonObject(R"({"kind":"terrain","asset_path":"project://Terrain/Automation.alasset","terrain":{"size_x":128,"size_z":128,)"
            R"("height_resolution_x":129,"height_resolution_z":129,"base_height":3}})");
        auto denied = Invoke(service, "asset.create", create, false);
        Require(!denied._success && denied._error._code == "permission_denied", "read-only trusted policy refuses terrain creation");
        auto traversal = create;
        traversal["asset_path"] = AutomationValue("project://../escape.alasset");
        Require(!Invoke(service, "asset.create", traversal)._success, "project path traversal refuses creation");
        const auto created = Ok(service, "asset.create", create);
        const Guid guid(created.at("asset_guid").AsString());
        Require(!guid.IsEmpty(), "asset.create terrain returns stable nonempty asset GUID");
        auto &resources = AssetSystem::Get();
        const auto handle = resources.GetHandle<TerrainAsset>(guid);
        const auto before = handle.Resolve();
        Require(before != nullptr && before->GetData()._height_resolution == Math::Vector2UInt(129u, 129u), "creation publishes requested terrain layout");
        const auto initial_revision = handle.GetRevision();
        const auto initial_edit = resources.Authoring().EditState(guid);
        const auto initial_hash = TerrainContentHash(before->GetData());
        auto duplicate = Invoke(service, "asset.create", create);
        Require(!duplicate._success && handle.GetRevision() == initial_revision, "duplicate creation never overwrites existing terrain");
        const auto description = Ok(service, "terrain.describe", Target(guid), false);
        Require(description.at("revision").IsString(), "terrain registry revision is a decimal string without JSON precision loss");
        const auto binding = description.at("instance_binding").AsObject();
        Require(binding.at("component_type").AsString() == "Ailu.ECS.TerrainComponent" && binding.at("asset_property").AsString() == "_terrain_guid",
                "public Terrain describe discovers stable component type and asset binding without source-code knowledge");
        const auto revision = description.at("revision").AsString();
        auto apply_args = Edit(guid, revision, "add_height", 2.0f);
        auto denied_apply = Invoke(service, "terrain.apply", apply_args, false);
        Require(!denied_apply._success && denied_apply._error._code == "permission_denied", "read-only trusted policy refuses apply");
        auto invalid_enum = JsonObject(AutomationJson::Write(AutomationValue(apply_args)));
        invalid_enum.at("operations").Array()[0].Object()["op"] = AutomationValue("imaginary_algorithm");
        auto bad_schema = Invoke(service, "terrain.preview", invalid_enum, false);
        Require(!bad_schema._success && bad_schema._error._code == "invalid_argument" && bad_schema._error._details.contains("argument"),
                "bad operation enum rejected by registry schema before handler");
        auto numeric_revision = apply_args;
        numeric_revision["expected_revision"] = AutomationValue(initial_revision);
        const auto numeric_rejected = Invoke(service, "terrain.preview", numeric_revision, false);
        Require(!numeric_rejected._success && numeric_rejected._error._code == "invalid_argument" &&
                numeric_rejected._error._details.contains("argument"), "numeric Terrain revision rejected before handler to avoid JSON precision ambiguity");
        auto precise_revision = apply_args;
        precise_revision["expected_revision"] = AutomationValue("9007199254740993");
        const auto precise_rejected = Invoke(service, "terrain.preview", precise_revision, false);
        Require(!precise_rejected._success && precise_rejected._error._code == "revision_conflict",
                "u64 decimal revision above double precision remains exact and conflicts without conversion");
        auto null_operations = apply_args;
        null_operations["operations"] = AutomationValue(nullptr);
        const auto null_rejected = Invoke(service, "terrain.preview", null_operations, false);
        Require(!null_rejected._success && null_rejected._error._code == "invalid_argument" && null_rejected._error._details.contains("argument"),
                "null operations rejected by typed registry before authoring handler");
        auto wrong_hash = apply_args;
        wrong_hash["expected_hash"] = AutomationValue("0000000000000000");
        const auto wrong_hash_result = Invoke(service, "terrain.apply", wrong_hash);
        Require(!wrong_hash_result._success && wrong_hash_result._error._code == "revision_conflict" && handle.GetRevision() == initial_revision,
                "expected baked content hash mismatch refuses blind overwrite");
        auto incompatible = JsonObject(AutomationJson::Write(AutomationValue(apply_args)));
        incompatible.at("operations").Array()[0].Object()["amplitude"] = AutomationValue(8.0f);
        const auto incompatible_result = Invoke(service, "terrain.preview", incompatible, false);
        Require(!incompatible_result._success && incompatible_result._error._code == "invalid_argument" && handle.GetRevision() == initial_revision,
                "operation-specific fields from another algorithm are rejected without mutation");
        const auto undo_count = EditorCommandManager::Get().UndoCount();
        auto preview = Ok(service, "terrain.preview", apply_args, false);
        Require(handle.GetRevision() == initial_revision && handle.Resolve() == before && EditorCommandManager::Get().UndoCount() == undo_count &&
                resources.Authoring().EditState(guid)._revision == initial_edit._revision, "preview preserves snapshot revision, edit revision and Undo count");
        Require(resources.Authoring().EditState(guid).IsDirty() == initial_edit.IsDirty(), "preview preserves persisted dirty state");
        auto mismatch = apply_args;
        mismatch["expected_candidate_hash"] = AutomationValue("0000000000000000");
        auto mismatched = Invoke(service, "terrain.apply", mismatch);
        Require(!mismatched._success && mismatched._error._code == "candidate_mismatch" && handle.GetRevision() == initial_revision,
                "candidate hash mismatch refuses publication");
        const auto safe_write = AutomationPermissionSet::With(EAutomationPermission::kSafeWrite);
        auto ungranted_save_args = apply_args;
        ungranted_save_args["save"] = AutomationValue(true);
        const auto ungranted_save = Invoke(service, "terrain.apply", ungranted_save_args, true, &safe_write);
        Require(!ungranted_save._success && ungranted_save._error._code == "permission_denied" && handle.GetRevision() == initial_revision &&
                EditorCommandManager::Get().UndoCount() == undo_count, "safe_write without destructive grant rejects save before committing candidate");
        const auto candidate_hash = preview.at("candidate_hash").AsString();
        apply_args["expected_candidate_hash"] = AutomationValue(candidate_hash);
        const auto safe_applied = Invoke(service, "terrain.apply", apply_args, true, &safe_write);
        Require(safe_applied._success && safe_applied._data.IsObject(), "safe_write alone permits unsaved Terrain apply");
        const auto committed = safe_applied._data.AsObject();
        Require(committed.at("content_hash").AsString() == candidate_hash && handle.GetRevision() > initial_revision &&
                EditorCommandManager::Get().UndoCount() == undo_count + 1u, "apply matches preview hash and creates exactly one managed Undo command");
        Require(before->GetData()._heights.front() == 3.0f && handle.Resolve()->GetData()._heights.front() == 5.0f,
                "relative AddHeight publishes immutable replacement and preserves held old snapshot");
        const auto committed_hash = TerrainContentHash(handle.Resolve()->GetData());
        const auto committed_revision = handle.GetRevision();
        const auto retry = Invoke(service, "terrain.apply", apply_args);
        Require(!retry._success && retry._error._code == "revision_conflict" && handle.GetRevision() == committed_revision &&
                TerrainContentHash(handle.Resolve()->GetData()) == committed_hash, "duplicate AddHeight with stale revision never applies twice");
        Require(Invoke(service, "editor.undo", {})._success && TerrainContentHash(handle.Resolve()->GetData()) == initial_hash &&
                handle.GetRevision() > committed_revision, "one Undo restores exact initial content with new revision");
        const auto undo_revision = handle.GetRevision();
        Require(Invoke(service, "editor.redo", {})._success && TerrainContentHash(handle.Resolve()->GetData()) == committed_hash &&
                handle.GetRevision() > undo_revision, "one Redo restores committed content with another new revision");
        const auto owned = Ok(service, "terrain.describe", Target(guid), false);
        auto recipe_args = Target(guid);
        recipe_args["expected_revision"] = AutomationValue(std::to_string(handle.GetRevision()));
        recipe_args["recipe"] = AutomationValue(AutomationObject{{"version", AutomationValue(1u)}, {"algorithm_version", AutomationValue(1u)},
            {"base_hash", owned.at("base_hash")}, {"operations", apply_args.at("operations")}});
        const auto before_recipe_revision = handle.GetRevision();
        const auto before_recipe_undo = EditorCommandManager::Get().UndoCount();
        Ok(service, "terrain.apply", recipe_args);
        Ok(service, "terrain.apply", recipe_args);
        Require(handle.GetRevision() == before_recipe_revision && TerrainContentHash(handle.Resolve()->GetData()) == committed_hash &&
                EditorCommandManager::Get().UndoCount() == before_recipe_undo,
                "repeated same fixed-base Recipe is idempotent and does not publish or accumulate relative AddHeight");
        Require(owned.at("recipe_version").AsUInt() == 3u && owned.at("recipe_record_count").AsString() == "1" &&
                owned.at("recipe_dab_count").AsString() == "1", "terrain.describe exposes grouped Recipe version, record and dab counts");
        AutomationArray record_rows;
        for (const auto &record : handle.Resolve()->GetRecipe()->_records)
            record_rows.emplace_back(AutomationObject{{"id", AutomationValue(record->_id.ToString())}, {"enabled", AutomationValue(record->_enabled)},
                {"operations", apply_args.at("operations")}});
        AutomationObject recipe_v2{{"version", AutomationValue(2u)}, {"algorithm_version", AutomationValue(1u)},
            {"base_hash", owned.at("base_hash")}, {"records", AutomationValue(std::move(record_rows))}};
        AutomationObject v2_request = Target(guid);
        v2_request["expected_revision"] = AutomationValue(std::to_string(handle.GetRevision()));
        v2_request["recipe"] = AutomationValue(recipe_v2);
        const String committed_hash_text = std::format("{:016x}", committed_hash);
        v2_request["expected_candidate_hash"] = AutomationValue(committed_hash_text);
        const u64 before_v2_revision = handle.GetRevision();
        const auto v2_preview = Invoke(service, "terrain.preview", v2_request, false);
        Require(v2_preview._success && v2_preview._data.AsObject().at("candidate_hash").AsString() == committed_hash_text &&
                handle.GetRevision() == before_v2_revision, "V2 Automation record replay previews the stored grouped Recipe without publishing");
        Require(Invoke(service, "terrain.apply", v2_request)._success && handle.GetRevision() == before_v2_revision,
                "V2 Automation replay of identical grouped records is idempotent");
        auto invalid_guid = Target(guid);
        invalid_guid["asset_guid"] = AutomationValue("invalid-guid");
        Require(!Invoke(service, "terrain.describe", invalid_guid, false)._success, "invalid GUID returns structured failure");
        auto too_many = Edit(guid, std::to_string(handle.GetRevision()), "add_height", 1.0f);
        auto &operations = too_many.at("operations").Array();
        const auto first = operations.front();
        while (operations.size() <= 128u)
            operations.push_back(first);
        auto exceeded = Invoke(service, "terrain.preview", too_many, false);
        Require(!exceeded._success && handle.GetRevision() > undo_revision, "operation payload over 128 refuses preview without publication");
        auto no_change = Edit(guid, std::to_string(handle.GetRevision()), "add_height", 0.0f);
        const auto no_change_revision = handle.GetRevision();
        const auto no_change_undo = EditorCommandManager::Get().UndoCount();
        auto unchanged = Ok(service, "terrain.apply", no_change);
        Require(handle.GetRevision() == no_change_revision && EditorCommandManager::Get().UndoCount() == no_change_undo,
                "no-change operation does not publish or add Undo");
        auto sample_args = Target(guid);
        sample_args["kind"] = AutomationValue("sample");
        sample_args["points"] = AutomationValue(AutomationArray{AutomationValue(JsonObject(R"({"x":0,"z":0})")),
            AutomationValue(JsonObject(R"({"x":128,"z":128})")), AutomationValue(JsonObject(R"({"x":-1,"z":64})"))});
        auto world_without_instance = sample_args;
        world_without_instance["coordinate_space"] = AutomationValue("world");
        const auto world_rejected = Invoke(service, "terrain.query", world_without_instance, false);
        Require(!world_rejected._success && world_rejected._error._code == "invalid_argument", "world query without explicit scene and instance rejected");
        const auto sampled = Ok(service, "terrain.query", sample_args, false);
        const auto &samples = sampled.at("samples").AsArray();
        Require(samples.size() == 3u && samples[0].AsObject().at("valid").AsBool() && samples[1].AsObject().at("valid").AsBool() &&
                !samples[2].AsObject().at("valid").AsBool() && sampled.at("partial").AsBool(),
                "sample preserves valid points and marks partial out-of-bounds point");
        Require(std::abs(samples[0].AsObject().at("height").AsFloat() - 5.0) < 1e-6 &&
                std::abs(samples[0].AsObject().at("slope_deg").AsFloat()) < 1e-6, "plane height and geometric slope match independent numeric oracle");
        auto stats_args = Target(guid);
        stats_args["kind"] = AutomationValue("region_stats");
        stats_args["sample_step_m"] = AutomationValue(4.0f);
        const auto stats = Ok(service, "terrain.query", stats_args, false);
        Require(stats.at("valid").AsBool() && std::abs(stats.at("mean_height").AsFloat() - 5.0) < 1e-6 &&
                stats.at("sample_count").AsUInt() <= 4096u, "bounded region statistics match constant-height oracle");
        stats_args["region"] = AutomationValue(JsonObject(R"({"min_x":200,"min_z":200,"max_x":210,"max_z":210})"));
        const auto empty = Ok(service, "terrain.query", stats_args, false);
        Require(!empty.at("valid").AsBool(), "empty region returns valid=false rather than fabricated zero statistics");
        auto flat_args = Target(guid);
        flat_args["kind"] = AutomationValue("find_flat_regions");
        flat_args["sample_step_m"] = AutomationValue(4.0f);
        flat_args["min_area_m2"] = AutomationValue(100.0f);
        flat_args["max_slope_deg"] = AutomationValue(0.01f);
        Ok(service, "terrain.query", flat_args, false);
        Require(handle.GetRevision() == no_change_revision, "flat-region read leaves CPU publication unchanged");
        auto map_args = Target(guid);
        map_args["kind"] = AutomationValue("height");
        map_args["resolution_x"] = AutomationValue(17u);
        map_args["resolution_z"] = AutomationValue(9u);
        const auto captured = Ok(service, "terrain.capture", map_args, false);
        const auto &metadata = captured.at("metadata").AsObject();
        Require(metadata.at("column_axis").AsString() == "+X" && metadata.at("row_axis").AsString() == "+Z" &&
                captured.at("mime_type").AsString() == "image/png", "top-down map declares axis direction and PNG image transport");
        const Path sentinel = root / "project/Assets/DoNotOverwrite.txt";
        Write(sentinel, "preserve-user-file");
        auto caller_path_args = map_args;
        caller_path_args["output_path"] = AutomationValue(sentinel.string());
        const auto caller_path = Invoke(service, "terrain.capture", caller_path_args, false);
        std::ifstream sentinel_stream(sentinel, std::ios::binary);
        const String sentinel_text{std::istreambuf_iterator<char>(sentinel_stream), {}};
        Require(sentinel_text == "preserve-user-file", "capture cannot overwrite arbitrary caller-supplied project path");
        if (caller_path._success)
        {
            const auto &controlled = caller_path._data.AsObject();
            const auto image_path = fs::weakly_canonical(controlled.at("image_path").AsString());
            const auto controlled_root = fs::weakly_canonical(root / "project/Saved/Automation/TerrainCapture");
            const auto relation = image_path.lexically_relative(controlled_root);
            Require(!relation.empty() && !relation.is_absolute() && *relation.begin() != "..", "map artifact remains inside canonical controlled root");
            Require(controlled.at("image_hash") == captured.at("image_hash"), "same snapshot and map settings reproduce identical encoded PNG hash");
        }
        else
            Require(caller_path._error._code == "invalid_argument", "caller path rejected with structured invalid_argument");
        map_args["resolution_x"] = AutomationValue(257u);
        Require(!Invoke(service, "terrain.capture", map_args, false)._success, "map resolution over 256 rejected without truncation");
        auto valid_args = Target(guid);
        valid_args["checks"] = AutomationValue(AutomationArray{AutomationValue("finite_heights"), AutomationValue("weight_sum"),
            AutomationValue("data_valid")});
        const auto validated = Ok(service, "terrain.validate", valid_args, false);
        for (const auto &check : validated.at("checks").AsArray())
            Require(check.AsObject().at("status").AsString() == "pass", "CPU validate reports explicit passing check");
        auto unsupported_args = Target(guid);
        unsupported_args["checks"] = AutomationValue(AutomationArray{AutomationValue("render_ready"), AutomationValue("terrain_collision_ready"),
            AutomationValue("height_query_vs_collision")});
        const auto unsupported = Ok(service, "terrain.validate", unsupported_args, false);
        for (const auto &check : unsupported.at("checks").AsArray())
            Require(check.AsObject().at("status").AsString() == "unsupported", "CPU-only asset without instance never claims GPU or collision validation pass");
        const Path manifest = root / "project/Assets/Terrain/Automation.alasset";
        HANDLE locked_file = CreateFileW(manifest.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Require(locked_file != INVALID_HANDLE_VALUE, "hold actual manifest replacement lock for save failure");
        auto save_failure_args = Edit(guid, std::to_string(handle.GetRevision()), "add_height", 0.0f);
        save_failure_args["save"] = AutomationValue(true);
        const auto before_failed_save_revision = handle.GetRevision();
        const auto before_failed_save_undo = EditorCommandManager::Get().UndoCount();
        const auto save_failure = Invoke(service, "terrain.apply", save_failure_args);
        CloseHandle(locked_file);
        Require(!save_failure._success && save_failure._error._code == "save_failed" && resources.Authoring().EditState(guid).IsDirty() &&
                handle.GetRevision() == before_failed_save_revision && EditorCommandManager::Get().UndoCount() == before_failed_save_undo,
                "actual save failure reports save_failed and preserves dirty content and Undo history");
        auto retry_save_args = Edit(guid, std::to_string(handle.GetRevision()), "add_height", 0.0f);
        retry_save_args["save"] = AutomationValue(true);
        const auto retried_save = Ok(service, "terrain.apply", retry_save_args);
        Require(retried_save.at("persistence").AsString() == "saved" && !resources.Authoring().EditState(guid).IsDirty(),
                "explicit Terrain no-change save retry succeeds after filesystem failure");
        const auto saved_revision = handle.GetRevision();
        Require(Invoke(service, "editor.undo", {})._success && TerrainContentHash(handle.Resolve()->GetData()) == initial_hash &&
                handle.GetRevision() > saved_revision, "actual successful no-change save preserves Undo lineage and monotonic revision");
        const auto saved_undo_revision = handle.GetRevision();
        Require(Invoke(service, "editor.redo", {})._success && TerrainContentHash(handle.Resolve()->GetData()) == committed_hash &&
                handle.GetRevision() > saved_undo_revision, "actual successful save preserves Redo lineage and monotonic revision");
        TerrainEditSession brush_session;
        String brush_error;
        TerrainBrushSettings brush_settings;
        brush_settings._tool = ETerrainBrushTool::kSculpt;
        brush_settings._radius = 8.0f;
        brush_settings._strength = 0.35f;
        brush_settings._height_rate = 2.0f;
        const TerrainStrokeSample brush_sample{{64.0f, 64.0f}, 0.1f, 0u};
        Require(brush_session.Begin(guid, &brush_error) && brush_session.BeginBrushStroke(brush_settings, &brush_error) &&
                brush_session.ApplyBrushStrokeSamples(std::span(&brush_sample, 1u), &brush_error) &&
                brush_session.CommitStroke()._success,
                "create a committed BrushStroke after the existing Agent Recipe record");
        TerrainEditSession layer_config_session;
        TerrainLayer updated_layer = handle.Resolve()->GetData()._layers.front();
        updated_layer._roughness = std::clamp(updated_layer._roughness * 0.75f, 0.0f, 1.0f);
        String layer_error;
        Require(layer_config_session.Begin(guid, &layer_error) &&
                layer_config_session.ConfigureLayer(updated_layer._guid, updated_layer, &layer_error) &&
                layer_config_session.Commit()._success,
                "commit LayerConfig metadata after Agent records and an interactive BrushStroke");
        auto append_agent_args = Edit(guid, std::to_string(handle.GetRevision()), "add_height", 0.25f);
        append_agent_args["save"] = AutomationValue(true);
        const auto append_agent = Ok(service, "terrain.apply", append_agent_args);
        const auto mixed_snapshot = AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid);
        const auto &mixed_records = mixed_snapshot->GetRecipe()->_records;
        Require(append_agent.at("saved").AsBool() && mixed_records.size() == 4u &&
                mixed_records[1]->_kind == TerrainRecipeRecord::EKind::kBrushStroke &&
                mixed_records[2]->_kind == TerrainRecipeRecord::EKind::kLayerConfig &&
                mixed_records[3]->_kind == TerrainRecipeRecord::EKind::kOperations,
                "Agent append preserves BrushStroke and LayerConfig ordering in the mixed Recipe");
        auto mixed_stats_args = Target(guid);
        mixed_stats_args["kind"] = AutomationValue("region_stats");
        mixed_stats_args["region"] = AutomationValue(JsonObject(R"({"min_x":0,"min_z":0,"max_x":128,"max_z":128})"));
        mixed_stats_args["sample_step_m"] = AutomationValue(4.0f);
        const auto mixed_stats = Ok(service, "terrain.query", mixed_stats_args, false);
        Require(mixed_stats.at("valid").AsBool() && mixed_stats.at("sample_count").AsUInt() > 0u,
                "Terrain analysis reads the baked result after mixed Agent append");
        const u64 mixed_hash = TerrainContentHash(mixed_snapshot->GetData());
        // Existing asset.save uses the editing revision (not the Terrain registry revision string).
        auto saved = Invoke(service, "asset.save", {{"asset_guid", AutomationValue(guid.ToString())},
            {"expected_revision", AutomationValue(resources.Authoring().EditState(guid)._revision)}});
        Require(saved._success && !resources.Authoring().EditState(guid).IsDirty(), "explicit existing asset.save persists edited Terrain");
        Write(root / "saved-identity.json", AutomationValue(AutomationObject{{"asset_guid", AutomationValue(guid.ToString())},
            {"content_hash", AutomationValue(std::format("{:016x}", mixed_hash))}}));
        EditorCommandManager::Get().Clear();
        StopResources();
        StartResources(root);
        const auto reopened = AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid);
        Require(reopened && TerrainContentHash(reopened->GetData()) == mixed_hash && reopened->GetRecipe() &&
                reopened->GetRecipe()->_records.size() == 4u &&
                reopened->GetRecipe()->_records[1]->_kind == TerrainRecipeRecord::EKind::kBrushStroke &&
                reopened->GetRecipe()->_records[2]->_kind == TerrainRecipeRecord::EKind::kLayerConfig &&
                reopened->GetRecipe()->_records[3]->_kind == TerrainRecipeRecord::EKind::kOperations,
                "AssetSystem close/reopen preserves ordered mixed Agent, BrushStroke and LayerConfig records");
        auto checkpoint_args = Target(guid);
        checkpoint_args["expected_revision"] = AutomationValue(std::to_string(AssetSystem::Get().GetHandle<TerrainAsset>(guid).GetRevision()));
        checkpoint_args["expected_hash"] = AutomationValue(std::format("{:016x}", TerrainContentHash(reopened->GetData())));
        const auto denied_checkpoint = Invoke(service, "terrain.checkpoint", checkpoint_args, true, &safe_write);
        Require(!denied_checkpoint._success && denied_checkpoint._error._code == "permission_denied",
                "Recipe checkpoint rejects safe_write without destructive history-rebase grant");
        const auto destructive = AutomationPermissionSet::With(EAutomationPermission::kDestructiveWrite);
        const u64 checkpoint_revision = AssetSystem::Get().GetHandle<TerrainAsset>(guid).GetRevision();
        const auto checkpointed = Invoke(service, "terrain.checkpoint", checkpoint_args, true, &destructive);
        const auto checkpoint_snapshot = AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid);
        Require(checkpointed._success && checkpoint_snapshot && checkpoint_snapshot->GetRecipe() &&
                checkpoint_snapshot->GetRecipe()->_records.empty() && TerrainContentHash(checkpoint_snapshot->GetData()) == mixed_hash &&
                AssetSystem::Get().GetHandle<TerrainAsset>(guid).GetRevision() > checkpoint_revision,
                "authorized checkpoint rebases the immutable Recipe base without changing baked content");
        Require(EditorCommandManager::Get().Undo()._success &&
                !AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid)->GetRecipe()->_records.empty() &&
                EditorCommandManager::Get().Redo()._success &&
                AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid)->GetRecipe()->_records.empty(),
                "checkpoint remains one managed Undo command and restores prior records exactly");

        auto shared_history = TerrainEditSession::SharedHistoryBudget();
        const u64 old_history_limit = shared_history->_limit_bytes;
        shared_history->_limit_bytes = 1u;
        const u64 bulk_revision = AssetSystem::Get().GetHandle<TerrainAsset>(guid).GetRevision();
        const u64 bulk_hash = TerrainContentHash(AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid)->GetData());
        auto denied_bulk_args = Edit(guid, std::to_string(bulk_revision), "add_height", 1.0f);
        const auto denied_bulk = Invoke(service, "terrain.apply", denied_bulk_args, true, &safe_write);
        Require(!denied_bulk._success && denied_bulk._error._code == "budget_exceeded" &&
                AssetSystem::Get().GetHandle<TerrainAsset>(guid).GetRevision() == bulk_revision &&
                TerrainContentHash(AssetSystem::Get().LoadSnapshot<TerrainAsset>(guid)->GetData()) == bulk_hash,
                "Automation over-budget bulk edit rejects by default without publication");
        auto unauthorized_bulk_args = denied_bulk_args;
        unauthorized_bulk_args["allow_non_undo"] = AutomationValue(true);
        const auto unauthorized_bulk = Invoke(service, "terrain.apply", unauthorized_bulk_args, true, &safe_write);
        Require(!unauthorized_bulk._success && unauthorized_bulk._error._code == "permission_denied" &&
                AssetSystem::Get().GetHandle<TerrainAsset>(guid).GetRevision() == bulk_revision,
                "Automation non-Undo option requires destructive_write before publication");
        const auto safe_destructive = AutomationPermissionSet::With(EAutomationPermission::kDestructiveWrite).Grant(EAutomationPermission::kSafeWrite);
        const auto allowed_bulk = Invoke(service, "terrain.apply", unauthorized_bulk_args, true, &safe_destructive);
        Require(allowed_bulk._success && allowed_bulk._data.AsObject().at("committed").AsBool() &&
                !allowed_bulk._data.AsObject().at("undoable").AsBool() &&
                AssetSystem::Get().GetHandle<TerrainAsset>(guid).GetRevision() > bulk_revision && EditorCommandManager::Get().UndoCount() == 0u &&
                shared_history->_used_bytes == 0u,
                "authorized over-budget Automation publish clears all managed command history and reports non-undoable");
        shared_history->_limit_bytes = old_history_limit;
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    if (argc != 2)
        return 2;
    const auto root = std::filesystem::absolute(argv[1]).lexically_normal();
    const auto relative_m2 = root.lexically_relative("F:/AiluEngine/TestArtifacts/TerrainInteractiveAuthoring/M2");
    const auto relative_m4 = root.lexically_relative("F:/AiluEngine/TestArtifacts/Terrain/M4");
    const auto relative_m5 = root.lexically_relative("F:/AiluEngine/TestArtifacts/Terrain/M5");
    const auto relative_merge = root.lexically_relative("F:/AiluEngine/TestArtifacts/Terrain/MainMerge");
    const auto within_stage = [](const auto &relative) { return !relative.empty() && !relative.is_absolute() && *relative.begin() != ".."; };
    if ((!within_stage(relative_m2) && !within_stage(relative_m4) && !within_stage(relative_m5) && !within_stage(relative_merge)) ||
        std::filesystem::exists(root))
        return 2;
    std::filesystem::create_directories(root / "project/Assets");
    std::filesystem::create_directories(root / "project/Library");
    std::filesystem::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "TerrainAutomationSmokeBackground");
    JobSystem::Init(2u);
    SceneManagement::SceneMgr::Init();
    String failure;
    try
    {
        Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
        StartResources(root);
        RegisterDefaultComponentDescriptors();
        AutomationAdapterRegistry::Get().Initialize();
        ComponentEditorRegistry::Get().Register<ECS::TerrainComponent>("Terrain", "Rendering", 238);
        EditorAutomationService service;
        service.Initialize();
        AutomationContentService::Register(service.Registry());
        AutomationAssetService::Register(service.Registry());
        AutomationWriteService::Register(service.Registry());
        AutomationTerrainService::Register(service.Registry());
        CheckGameRecipe(service, root);
        CheckNumericOracles(service, root);
        CheckAuthoring(service, root);
        service.Finalize();
    }
    catch (const std::exception &exception)
    {
        failure = exception.what();
        std::cerr << "FAIL " << failure << '\n';
    }
    EditorCommandManager::Get().Clear();
    StopResources();
    SceneManagement::SceneMgr::Shutdown();
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    Write(root / "registry-transcript.json", AutomationValue(s_transcript));
    Write(root / "result.json", AutomationValue(AutomationObject{{"passed", AutomationValue(failure.empty())}, {"failure", AutomationValue(failure)},
        {"check_count", AutomationValue(static_cast<u64>(s_checks.size()))}, {"checks", AutomationValue(s_checks)},
        {"evidence_level", AutomationValue("CPU real registry and production handlers; native MCP transport is a separate runner")}}));
    std::cout << "TerrainAutomationSmoke " << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks.size() << '\n';
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return failure.empty() ? 0 : 1;
}
