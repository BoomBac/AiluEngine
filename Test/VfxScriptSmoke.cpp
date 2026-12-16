#include "Assets/Documents/SceneDocuments.h"
#include "Objects/Type.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Components/ScriptComponents.h"
#include "Assets/AssetEditor.h"
#include "Assets/ScriptAsset.h"
#include "BuildPipeline/BuildAssetGraph.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Script/ScriptDeclarations.h"
#include "Framework/Script/ScriptSystem.h"
#include "Framework/Script/ScriptVfx.h"
#include "Scene/Scene.h"
#include "Scene/EntitySerializer.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxSystem.h"
#include "Render/Vfx/VfxRenderData.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace Ailu;
namespace fs = std::filesystem;
namespace
{
    u32 s_checks = 0u;
    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
        ++s_checks;
    }
    void Write(const fs::path &path, const String &text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << text;
        Require(file.good(), "write isolated Lua fixture");
    }
    String Replace(String text, const String &token, const String &value)
    {
        size_t position = 0u;
        while ((position = text.find(token, position)) != String::npos)
        {
            text.replace(position, token.size(), value);
            position += value.size();
        }
        return text;
    }
    VfxParameterDesc Parameter(EVfxParameterType type, EVfxParameterTarget target, const Guid &emitter, const String &name)
    {
        VfxParameterDesc parameter;
        parameter._name = name;
        parameter._type = type;
        parameter._default_value._type = type;
        parameter._minimum = type == EVfxParameterType::kVector ? -4.0f : 0.0f;
        parameter._maximum = type == EVfxParameterType::kBool ? 1.0f : 4.0f;
        parameter._default_value._value = type == EVfxParameterType::kFloat ? Vector4f(1.0f, 0.0f, 0.0f, 0.0f) :
                                           type == EVfxParameterType::kColor ? Vector4f(1.0f) : Vector4f(0.0f);
        parameter._default_value._bool_value = true;
        parameter._bindings = {{emitter, target}};
        return parameter;
    }
    void Shutdown()
    {
        if (auto *scripts = ScriptSystem::TryGet())
        {
            scripts->Finalize();
            ScriptSystem::Shutdown();
        }
        SceneManagement::SceneShutdownContext context;
        SceneManagement::SceneMgr::Get().ShutdownScenes(context);
        SceneManagement::SceneMgr::Shutdown();
        if (auto *resources = AssetSystem::TryGet())
        {
            resources->BeginShutdown();
            resources->Drain();
            resources->ReleaseRuntimeResources();
            AssetSystem::Shutdown();
        }
    }
}

#include "VfxChildrenScriptSmoke.h"

int main(int argc, char **argv)
{
#if !AILU_ENABLE_LUA_SCRIPTING
    std::cerr << "VfxScriptSmoke requires AILU_ENABLE_LUA_SCRIPTING=ON\n";
    return 2;
#else
    if (argc < 2 || argc > 3 || (argc == 3 && String(argv[2]) != "--children-only"))
    {
        std::cerr << "usage: VfxScriptSmoke <fresh-F-artifact-directory> [--children-only]\n";
        return 2;
    }
    const fs::path root = fs::weakly_canonical(fs::absolute(argv[1]));
    const fs::path allowed = fs::weakly_canonical("F:/AiluEngine/TestArtifacts");
    const auto relative = root.lexically_relative(allowed);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." || fs::exists(root))
    {
        std::cerr << "VfxScriptSmoke requires a fresh directory under F:/AiluEngine/TestArtifacts\n";
        return 2;
    }
    fs::create_directories(root / "project/Assets/Scripts");
    fs::create_directories(root / "project/Library");
    Write(root / "EngineRes/assetdb.alasset", "{\"assets\":[]}");
    fs::current_path(root);
    LogMgr::Init();
    Allocator::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    JobSystem::Init(2u);
    Core::ThreadPool::Init(4u, "VfxLuaSmokeBackground");
    SceneManagement::SceneMgr::Init();
    int result = 0;
    try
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
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU-only AssetSystem initialized");
        auto &resources = AssetSystem::Get();
        if (argc == 3)
        {
            RunChildrenScriptSmoke(root, resources);
        }
        else
        {
            VfxEffectDesc description;
            auto &emitter = description._emitters.front();
            emitter._space = EVfxSimulationSpace::kWorld;
            emitter._capacity = 16u;
            emitter._duration = 0.05f;
            emitter._initialize._lifetime = {0.1f, 0.1f};
            emitter._initialize._speed = {0.0f, 0.0f};
            emitter._emission._rate = 0.0f;
            emitter._emission._bursts = {{0.0f, 2u}, {0.033f, 1u}};
            description._parameters = {
                    Parameter(EVfxParameterType::kFloat, EVfxParameterTarget::kSizeMultiplier, emitter._id, "Size"),
                    Parameter(EVfxParameterType::kVector, EVfxParameterTarget::kBirthVelocity, emitter._id, "Velocity"),
                    Parameter(EVfxParameterType::kColor, EVfxParameterTarget::kColorMultiplier, emitter._id, "Color"),
                    Parameter(EVfxParameterType::kBool, EVfxParameterTarget::kEmissionEnabled, emitter._id, "Emitting")};
            Require(ValidateVfxEffect(description), "Lua parameter fixture passes production asset validation");
            auto vfx = MakeRef<VfxAsset>("LuaSkill");
            vfx->SetDescription(description);
            const String asset_uri = "project://Vfx/LuaSkill.alasset";
            const auto saved = resources.Authoring().CreateAndSave(asset_uri, vfx);
            Require(saved._success, "VFX dependency saved through normal handler");
            String source = R"lua(local Skill = {}
    -- @property
    Skill.effect = VfxAsset('project://Vfx/LuaSkill.alasset')
    -- @property
    Skill.alias = ScriptAssetValue.vfx_asset('project://Vfx/LuaSkill.alasset')
    function Skill:trigger_skill()
        local entity = self.scene:spawn_vfx(self.effect, Vec3(1,2,3))
        assert(entity:is_valid())
        local handle = entity:get_vfx()
        assert(handle and handle:is_valid() and handle:get_state() == 'playing')
        assert(handle:set_float('$size$', 2))
        assert(handle:set_vector('$velocity$', Vec3(0,2,0)))
        assert(handle:set_color('$color$', Color(0.1,0.2,0.4,1)))
        assert(handle:set_bool('$emitting$', true))
        saved_vfx, saved_entity = handle, entity
        skill_count = skill_count + 1
    end
    function Skill:on_create()
        assert(self.effect.valid and self.alias.valid)
        skill_count = 0
        input_token = input:on_performed('Skill', function() self:trigger_skill() end)
        assert(input_token ~= 0)
        lua_created = true
    end
    return Skill
    )lua";
            const char *tokens[] = {"$size$", "$velocity$", "$color$", "$emitting$"};
            for (u32 index = 0u; index < 4u; ++index)
                source = Replace(std::move(source), tokens[index], description._parameters[index]._id.ToString());
            const auto analysis = AnalyzeScriptDeclarations(source);
            Require(!analysis._has_dynamic_resources && analysis._resources.size() == 2u && analysis._resources[0]._asset_type == "VfxAsset" &&
                            analysis._resources[1]._asset_type == "VfxAsset", "both VfxAsset factories participate in static declaration closure");
            Write(root / "project/Assets/Scripts/Skill.lua", source);
            const auto script_asset = resources.Authoring().CreateAndSave("project://Scripts/Skill.alasset", MakeRef<ScriptAsset>("project://Scripts/Skill.lua"));
            Require(script_asset._success, "ScriptAsset handler saves actual Lua source and derives typed VFX dependencies");
            const auto dependencies = resources.GetAssetDependencies(script_asset._guid);
            Require(std::any_of(dependencies._dependencies.begin(), dependencies._dependencies.end(),
                                [&](const auto &item) { return item._guid == saved._guid; }), "Script runtime dependency contains the referenced VFX");
            Build::BuildAssetNode node;
            node._guid = script_asset._guid;
            node._type = ScriptAsset::StaticType()->FullName();
            Vector<Build::BuildDiagnostic> build_diagnostics;
            const auto script_document = AssetSystem::GetResSysPath("project://Scripts/Skill.alasset").wstring();
            // The standalone reader preserves raw Script declarations; its owner must supply a logical URI for source resolution.
            node._logical_path = L"project://Scripts/Skill.alasset";
            const bool collected_document = Build::BuildAssetGraphCollector::CollectDocumentReferences(script_document, node, build_diagnostics);
            String document_diagnostics;
            for (const auto &diagnostic: build_diagnostics)
            {
                document_diagnostics += diagnostic._code + ": " + diagnostic._message + "\n";
                std::cerr << diagnostic._code << ": " << diagnostic._message << '\n';
            }
            Write(root / "script-document-diagnostics.txt", document_diagnostics);
            Require(collected_document, "Script declaration reader resolves current source using its logical URI");
            Require(node._resource_reference_mode == "closed" && node._script_resources.size() == 2u &&
                            std::all_of(node._script_resources.begin(), node._script_resources.end(), [&](const auto &resource)
                                        { return resource._asset_type == "VfxAsset" && resource._reference == asset_uri; }),
                    "standalone Script reader independently derives both typed VFX declarations from current source");
            // Exercise the real registry-backed resolver, rather than treating raw URI declarations as already-resolved GUID edges.
            auto closure_scene = MakeRef<SceneManagement::Scene>("LuaBuildClosure", false);
            const auto closure_controller = closure_scene->AddObject("ClosureController");
            closure_scene->GetRegister().AddComponent<ECS::ScriptComponent>(closure_controller, script_asset._guid);
            auto closure_document = MakeRef<SceneAssetDocument>();
            String closure_error;
            Require(SceneManagement::EntitySerializer::BuildSceneDocument(*closure_scene, *closure_document, &closure_error),
                    "capture minimal real Scene containing the Script component");
            const auto closure_saved = resources.Authoring().CreateAndSave("project://Scenes/Main.almap", closure_document);
            Require(closure_saved._success && resources.Authoring().SaveDatabase(EAssetDomain::kProject), "persist typed Scene/Script/VFX graph inputs");
            Write(root / "project/VfxLua.ailuproject", R"json({"_file_version":1,"_project_name":"Vfx Lua closure",
                  "_project_guid":"f09c1f80-8273-4b08-beb0-a167ee6ca201","_startup_scene":"Assets/Scenes/Main.almap"})json");
            Write(root / "project/Config/BuildProfiles.json", R"json({"version":1,"profiles":{"vfx_lua":{
                  "platform":"windows_x64","configuration":"development","scenes":["project://Scenes/Main.almap"],
                  "additionalAssets":[],"dynamicReferencePolicy":"strict","packageFormat":"loose"}}})json");
            Build::BuildGraphRequest request;
            request._project_file_path = (root / "project/VfxLua.ailuproject").wstring();
            request._profile_name = "vfx_lua";
            request._engine_asset_root = (root / "EngineRes").wstring();
            request._output_directory = (root / "build-closure").wstring();
            const auto graph = Build::BuildAssetGraphCollector::Collect(request);
            String graph_diagnostics;
            for (const auto &diagnostic: graph._diagnostics)
            {
                graph_diagnostics += diagnostic._code + ": " + diagnostic._message + "\n";
                std::cerr << diagnostic._code << ": " << diagnostic._message << '\n';
            }
            Write(root / "script-graph-diagnostics.txt", graph_diagnostics);
            Require(graph._success && graph._nodes.size() == 3u, "real strict build closure contains exactly Scene, Script and declared VFX");
            const auto script_node = std::find_if(graph._nodes.begin(), graph._nodes.end(),
                                                   [&](const auto &entry) { return entry._guid == script_asset._guid; });
            Require(script_node != graph._nodes.end() &&
                            std::any_of(script_node->_references.begin(), script_node->_references.end(),
                                        [&](const auto &reference) { return reference._guid == saved._guid; }) &&
                            std::any_of(graph._nodes.begin(), graph._nodes.end(), [&](const auto &entry) { return entry._guid == saved._guid; }),
                    "real build resolver converts current typed VFX URI declarations into the required GUID dependency");
            ScriptSystem::Init();
            auto &scripts = ScriptSystem::Get();
            Require(scripts.Initialize() == 0 && scripts.IsEnabled(), "real generated Lua bindings initialized");
            Require(scripts.RunString("assert(not VfxAsset().valid and not ScriptAssetValue.vfx_asset().valid)\n"
                                      "assert(VfxAsset('" + asset_uri + "').valid)\n"
                                      "assert(ScriptAssetValue.vfx_asset('" + saved._guid.ToString() + "').valid)\n"
                                      "assert(not pcall(function() VfxAsset('project://Scripts/Skill.alasset') end))\n"),
                    "both generated typed VFX factories are opaque and reject wrong asset types");
            auto editing = MakeRef<SceneManagement::Scene>("VfxLuaEdit", false);
            auto &scenes = SceneManagement::SceneMgr::Get();
            scenes.OpenTemporaryScene(editing);
            const auto authored = editing->AddObject("AuthoredVfx");
            auto &authored_component = editing->GetRegister().AddComponent<ECS::VfxComponent>(authored);
            authored_component._asset_guid = saved._guid;
            authored_component._play_on_awake = false;
            ScriptEntity authored_entity;
            authored_entity._scene = editing.get();
            authored_entity._entity = authored;
            const auto editing_handle = ScriptVfx::FromEntity(authored_entity);
            Require(editing_handle.IsValid(), "native factory captures editing Scene lifetime identity");
            const auto edit_count = editing->GetRegister().EntityNum();
            Require(!ScriptScene::CurrentScene().SpawnVfx(ScriptAssetValue::FromReference("VfxAsset", asset_uri), Vector3f(0.0f)).IsValid() &&
                            editing->GetRegister().EntityNum() == edit_count, "one-shot helper refuses to author the Edit Scene");
            scenes.EnterPlayMode();
            auto *runtime = scenes.ActiveScene();
            Require(scenes.IsPlaying() && runtime != editing.get() && !editing_handle.IsValid() && !editing_handle.Play(),
                    "same full Entity identity in a Play clone does not authorize an editing-Scene handle");
            Require(scripts.RunString("local scene=ScriptScene.current_scene()\n"
                                      "local entity=scene:create_entity('ComponentApi')\n"
                                      "assert(ScriptComponent.add(entity,'Ailu.ECS.VfxComponent'))\n"
                                      "local handle=entity:get_vfx()\n"
                                      "assert(handle and handle:is_valid() and not handle:play())\n"
                                      "assert(entity:remove_component('Ailu.ECS.VfxComponent') and not handle:is_valid())\n"
                                      "entity:destroy()\n"
                                      "assert(not scene:spawn_vfx(VfxAsset(),Vec3(0,0,0)):is_valid())\n"),
                    "generated Entity add/remove and empty typed one-shot paths validate VFX without generic runtime field writes");
            const auto controller = runtime->AddObject("SkillController");
            auto &component = runtime->GetRegister().AddComponent<ECS::ScriptComponent>(controller, script_asset._guid);
            scripts.FixedUpdateComponent(runtime, controller, component, 1.0f / 60.0f);
            Require(scripts.GetGlobalBool("lua_created") && scripts.ActiveSubscriptionCount() == 1u,
                    "actual ScriptComponent on_create registers the generated semantic input callback");
            const auto revision = resources.Authoring().EditState(saved._guid)._revision;
            const auto generation = resources.GetHandle<VfxAsset>(saved._guid).GetRevision();
            scripts.GetInput().NotifyPerformed("Skill");
            Require(scripts.GetGlobalInt("skill_count") == 1, "semantic Skill action callback spawns and configures one real VFX instance");
            Require(scripts.RunString("assert(saved_vfx:is_valid())"), "generated Lua userdata resolves the spawned instance");
            auto handle = ScriptVfx::FromEntity(ScriptScene::CurrentScene().FindEntityByName("VfxOneShot"));
            Require(handle.IsValid(), "Lua-created entity also resolves through the same native weak-handle factory");
            bool worker_rejected = false;
            std::thread worker([&]
            {
                worker_rejected = !handle.IsValid() && !handle.Play() && !handle.SetFloat(description._parameters[0]._id.ToString(), 1.0f) &&
                                  handle.GetState() == "invalid";
            });
            worker.join();
            Require(worker_rejected && handle.IsValid(), "foreign thread fails before dereferencing Scene; owner handle remains usable");
            constexpr f32 kStep = 1.0f / 60.0f;
            scenes.Tick(kStep);
            auto *system = runtime->GetRegister().GetSystem<ECS::VfxSystem>();
            Vector<VfxParticleSample> samples;
            String error;
            Require(system && system->Sample(runtime->GetRegister(), handle._entity, Guid::EmptyGuid(), 16u, samples, error) && !samples.empty(),
                    "gameplay instance exposes actual CPU simulation samples");
            Require(std::abs(samples.front()._size.x - 2.0f) < 0.0001f && std::abs(samples.front()._color.x - 0.1f) < 0.0001f &&
                            std::abs(samples.front()._color.z - 0.4f) < 0.0001f, "Lua typed size/color overrides reach the shared runtime evaluator");
            Require(std::abs(samples.front()._position.x - 1.0f) < 0.0001f &&
                            std::abs(samples.front()._position.y - (2.0f + 2.0f * kStep)) < 0.0001f &&
                            std::abs(samples.front()._position.z - 3.0f) < 0.0001f,
                    "one-shot birth uses the requested world position and advances one step with typed birth velocity");
            Require(scripts.RunString("assert(saved_vfx:pause() and saved_vfx:get_state()=='paused')"), "generated Lua Pause changes actual instance state");
            ECS::VfxRuntimeSnapshot paused;
            Require(system->Inspect(runtime->GetRegister(), handle._entity, paused, error), "inspect paused instance");
            scenes.Tick(kStep);
            ECS::VfxRuntimeSnapshot still_paused;
            Require(system->Inspect(runtime->GetRegister(), handle._entity, still_paused, error) &&
                            still_paused._diagnostics._tick == paused._diagnostics._tick, "Lua Pause freezes shared simulation tick");
            Require(scripts.RunString("assert(saved_vfx:resume() and saved_vfx:get_state()=='playing')\n"
                                      "assert(not saved_vfx:set_float('" + description._parameters[0]._id.ToString() + "',99))\n"
                                      "assert(not saved_vfx:set_bool('" + description._parameters[0]._id.ToString() + "',true))\n"
                                      "assert(not saved_vfx:set_float('bad-guid',1))\n"
                                      "assert(saved_vfx:clear_parameter('" + description._parameters[0]._id.ToString() + "'))\n"
                                      "assert(saved_vfx:stop_clear() and saved_vfx:get_state()=='stopped')\n"
                                      "assert(saved_vfx:restart() and saved_vfx:play())\n"
                                      "assert(saved_vfx:stop())\n"), "generated typed validation/reset/playback methods execute actual runtime controls");
            const auto first_entity = handle._entity;
            const auto first_handle = handle;
            for (u32 step = 0u; step < 30u; ++step)
                scenes.Tick(kStep);
            Require(!handle.IsValid() && handle.GetState() == "invalid" && !runtime->IsValidEntity(first_entity),
                    "dedicated one-shot entity auto-destroys after drain; stale handle rejects safely");
            scripts.GetInput().NotifyPerformed("Skill");
            Require(scripts.GetGlobalInt("skill_count") == 2, "same semantic skill action can trigger a second effect after release");
            handle = ScriptVfx::FromEntity(ScriptScene::CurrentScene().FindEntityByName("VfxOneShot"));
            Require(handle.IsValid() && handle._entity != first_entity && !first_handle.IsValid() && !first_handle.Play(),
                    "full Entity generation distinguishes a repeated spawn from the old Lua/native handle");
            Require(resources.Authoring().EditState(saved._guid)._revision == revision &&
                            resources.GetHandle<VfxAsset>(saved._guid).GetRevision() == generation,
                    "Lua gameplay overrides never mutate or republish the shared VfxAsset");
            scripts.OnSceneDestroyed(runtime);
            Require(scripts.ActiveSubscriptionCount() == 0u, "scene script shutdown revokes semantic input subscription");
            scenes.ExitPlayMode();
            scenes.ReleaseRetiredRuntimeScene();
            Require(!handle.IsValid() && !handle.Play() && !handle.SetBool(description._parameters[3]._id.ToString(), true) && editing_handle.IsValid(),
                    "runtime Scene destruction invalidates its weak handle without invalidating the independent authored Scene");
            Require(scripts.RunString("assert(not saved_vfx:is_valid() and not saved_vfx:play() and saved_vfx:get_state()=='invalid')"),
                    "retained Lua userdata safely rejects after Scene destruction");
            Write(root / "VfxScriptSmoke-report.json", "{\"result\":\"PASS\",\"checks\":" + std::to_string(s_checks) +
                    ",\"lua\":\"normal generated bindings\",\"trigger\":\"synthetic semantic Skill router\",\"physical_input\":false,"
                    "\"gpu_visual\":\"NOT_RUN\",\"player\":\"NOT_RUN\"}");
        }
        Shutdown();
        std::cout << "VfxScriptSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &exception)
    {
        std::cerr << "VfxScriptSmoke FAIL: " << exception.what() << '\n';
        try { Shutdown(); } catch (...) {}
        result = 1;
    }
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
#endif
}
