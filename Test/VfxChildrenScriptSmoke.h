#pragma once

#if AILU_ENABLE_LUA_SCRIPTING

namespace
{
    void RunChildrenScriptSmoke(const fs::path &root, AssetSystem &resources)
    {
        constexpr f32 kStep = 1.0f / 60.0f;
        const auto effect = [](f32 lifetime)
        {
            VfxEffectDesc description;
            auto &emitter = description._emitters.front();
            emitter._space = EVfxSimulationSpace::kWorld;
            emitter._capacity = 4u;
            emitter._duration = lifetime;
            emitter._initialize._lifetime = {lifetime, lifetime};
            emitter._initialize._speed = {0.0f, 0.0f};
            emitter._emission._rate = 0.0f;
            emitter._emission._bursts = {{0.0f, 1u}};
            return description;
        };
        const auto save = [&](const String &uri, const VfxEffectDesc &description)
        {
            Require(ValidateVfxEffect(description), "child fixture passes production codec validation");
            auto asset = MakeRef<VfxAsset>("LuaChildFixture");
            asset->SetDescription(description);
            const auto result = resources.Authoring().CreateAndSave(uri, asset);
            if (!result._success)
                throw std::runtime_error("child fixture save: " + result._code + ": " + result._message);
            return result._guid;
        };
        const Guid grandchild_guid = save("project://Vfx/Grandchild.alasset", effect(0.1f));
        auto child_description = effect(0.2f);
        VfxEventDesc child_complete;
        child_complete._name = "Child complete";
        child_complete._trigger = EVfxEventTrigger::kEffectComplete;
        child_complete._child_asset_guid = grandchild_guid;
        child_description._events.push_back(child_complete);
        const Guid child_guid = save("project://Vfx/Child.alasset", child_description);
        auto parent_description = effect(0.05f);
        parent_description._emitters.front()._initialize._lifetime = {0.03f, 0.03f};
        VfxEventDesc gameplay;
        gameplay._name = "Skill child";
        gameplay._trigger = EVfxEventTrigger::kGameplay;
        gameplay._child_asset_guid = child_guid;
        VfxEventDesc parent_complete;
        parent_complete._name = "Parent complete";
        parent_complete._trigger = EVfxEventTrigger::kEffectComplete;
        parent_complete._child_asset_guid = child_guid;
        parent_description._events = {gameplay, parent_complete};
        const String parent_uri = "project://Vfx/Parent.alasset";
        const Guid parent_guid = save(parent_uri, parent_description);
        String source = R"lua(local Skill = {}
-- @property
Skill.effect = VfxAsset('project://Vfx/Parent.alasset')
function Skill:on_create()
    skill_count = 0
    spawn_parent = function()
        saved_entity = self.scene:spawn_vfx(self.effect, Vec3(1,0,0))
        assert(saved_entity:is_valid())
        saved_vfx = saved_entity:get_vfx()
        assert(saved_vfx and saved_vfx:is_valid())
    end
    spawn_parent()
    input_token = input:on_performed('ChildSkill', function()
        assert(saved_vfx:trigger('$gameplay$'))
        skill_count = skill_count + 1
    end)
    assert(input_token ~= 0)
    lua_children_created = true
end
return Skill
)lua";
        source = Replace(source, "$gameplay$", gameplay._id.ToString());
        Write(root / "project/Assets/Scripts/ChildSkill.lua", source);
        const auto script_saved = resources.Authoring().CreateAndSave("project://Scripts/ChildSkill.alasset",
                                                                 MakeRef<ScriptAsset>("project://Scripts/ChildSkill.lua"));
        Require(script_saved._success, "normal Script handler derives typed parent dependency from actual Lua source");
        auto closure_scene = MakeRef<SceneManagement::Scene>("ChildBuildClosure", false);
        const auto closure_controller = closure_scene->AddObject("ClosureController");
        closure_scene->GetRegister().AddComponent<ECS::ScriptComponent>(closure_controller, script_saved._guid);
        auto document = MakeRef<SceneAssetDocument>();
        String error;
        Require(SceneManagement::EntitySerializer::BuildSceneDocument(*closure_scene, *document, &error), "serialize real child closure Scene");
        const auto scene_saved = resources.Authoring().CreateAndSave("project://Scenes/Main.almap", document);
        Require(scene_saved._success && resources.Authoring().SaveDatabase(EAssetDomain::kProject), "persist five real closure assets");
        Write(root / "project/Children.ailuproject", R"json({"_file_version":1,"_project_name":"VFX children closure",
              "_project_guid":"eca1568f-873f-47b5-9e4e-7e95c9cf8b71","_startup_scene":"Assets/Scenes/Main.almap"})json");
        Write(root / "project/Config/BuildProfiles.json", R"json({"version":1,"profiles":{"children":{
              "platform":"windows_x64","configuration":"development","scenes":["project://Scenes/Main.almap"],
              "additionalAssets":[],"dynamicReferencePolicy":"strict","packageFormat":"loose"}}})json");
        Build::BuildGraphRequest request;
        request._project_file_path = (root / "project/Children.ailuproject").wstring();
        request._profile_name = "children";
        request._engine_asset_root = (root / "EngineRes").wstring();
        request._output_directory = (root / "build-closure").wstring();
        const auto graph = Build::BuildAssetGraphCollector::Collect(request);
        String graph_diagnostics;
        for (const auto &diagnostic: graph._diagnostics)
        {
            graph_diagnostics += diagnostic._code + ": " + diagnostic._message + "\n";
            std::cerr << diagnostic._code << ": " << diagnostic._message << '\n';
        }
        Write(root / "children-graph-diagnostics.txt", graph_diagnostics);
        Require(graph._success && graph._nodes.size() == 5u, "strict real closure contains exactly Scene, Script, Parent, Child and Grandchild");
        const auto has_edge = [&](Guid from, Guid to)
        {
            const auto node = std::find_if(graph._nodes.begin(), graph._nodes.end(), [&](const auto &value) { return value._guid == from; });
            return node != graph._nodes.end() && std::any_of(node->_references.begin(), node->_references.end(),
                                                            [&](const auto &value) { return value._guid == to; });
        };
        Require(has_edge(scene_saved._guid, script_saved._guid) && has_edge(script_saved._guid, parent_guid) &&
                        has_edge(parent_guid, child_guid) && has_edge(child_guid, grandchild_guid), "strict collector resolves each transitive typed edge");
        ScriptSystem::Init();
        auto &scripts = ScriptSystem::Get();
        Require(scripts.Initialize() == 0 && scripts.IsEnabled(), "actual generated Lua bindings initialized for children");
        auto editing = MakeRef<SceneManagement::Scene>("ChildrenEdit", false);
        auto &scenes = SceneManagement::SceneMgr::Get();
        scenes.OpenTemporaryScene(editing);
        const auto authored = editing->AddObject("AuthoredParent");
        auto &authored_component = editing->GetRegister().AddComponent<ECS::VfxComponent>(authored);
        authored_component._asset_guid = parent_guid;
        authored_component._play_on_awake = false;
        ScriptEntity authored_entity;
        authored_entity._scene = editing.get();
        authored_entity._entity = authored;
        const auto editing_handle = ScriptVfx::FromEntity(authored_entity);
        scenes.EnterPlayMode();
        auto *runtime = scenes.ActiveScene();
        Require(scenes.IsPlaying() && runtime != editing.get() && !editing_handle.Trigger(gameplay._id.ToString()),
                "cross-Scene editing handle cannot trigger its runtime clone");
        const auto controller = runtime->AddObject("ChildSkillController");
        auto &component = runtime->GetRegister().AddComponent<ECS::ScriptComponent>(controller, script_saved._guid);
        scripts.FixedUpdateComponent(runtime, controller, component, kStep);
        Require(scripts.GetGlobalBool("lua_children_created") && scripts.ActiveSubscriptionCount() == 1u,
                "real Lua component owns one semantic input callback");
        auto handle = ScriptVfx::FromEntity(ScriptScene::CurrentScene().FindEntityByName("VfxOneShot"));
        Require(handle.IsValid(), "Lua one-shot helper created real parent entity");
        auto *system = runtime->GetRegister().GetSystem<ECS::VfxSystem>();
        Write(root / "children-runtime-trace.csv", "tick,root_state,state,alive,children,pending,spawned,retired,dropped,error\n");
        const auto inspect = [&](ECS::VfxRuntimeSnapshot &snapshot)
        {
            if (system == nullptr || !system->Inspect(runtime->GetRegister(), handle._entity, snapshot, error))
                throw std::runtime_error("inspect child composition: " + error);
            std::ofstream trace(root / "children-runtime-trace.csv", std::ios::app);
            trace << snapshot._composition_tick << ',' << static_cast<u32>(snapshot._root_state) << ',' << static_cast<u32>(snapshot._state)
                  << ',' << snapshot._diagnostics._alive << ',' << snapshot._children.size() << ',' << snapshot._pending_events << ','
                  << snapshot._children_spawned << ',' << snapshot._children_retired << ',' << snapshot._dropped_events << ','
                  << snapshot._last_event_error_code << '\n';
        };
        const auto revision = resources.Authoring().EditState(parent_guid)._revision;
        Require(scripts.RunString("assert(not saved_vfx:trigger('bad-guid'))\n"
                                  "assert(not saved_vfx:trigger('" + Guid::Generate().ToString() + "'))\n"
                                  "assert(not saved_vfx:trigger('" + parent_complete._id.ToString() + "'))\n"),
                "generated Trigger rejects malformed, unknown and non-gameplay event GUIDs");
        scripts.GetInput().NotifyPerformed("ChildSkill");
        ECS::VfxRuntimeSnapshot state;
        inspect(state);
        Require(scripts.GetGlobalInt("skill_count") == 1 && state._pending_events == 1u && state._children.empty(),
                "actual Lua Skill callback only queues; it neither spawns nor advances immediately");
        bool worker_rejected = false;
        std::thread worker([&] { worker_rejected = !handle.Trigger(gameplay._id.ToString()); });
        worker.join();
        Require(worker_rejected && handle.IsValid(), "Trigger rejects worker thread before Scene access");
        scenes.Tick(kStep);
        inspect(state);
        Require(state._children.size() == 1u && state._children.front()._instance_serial > 0u && state._children.front()._parent_serial == 0u &&
                        state._children.front()._depth == 1u && state._children.front()._asset_guid == child_guid &&
                        state._children.front()._source_event_id == gameplay._id, "next fixed step publishes stable child owner and event identities");
        Vector<VfxParticleSample> samples;
        Require(system->Sample(runtime->GetRegister(), handle._entity, Guid::EmptyGuid(), 4u, samples, error, true,
                               state._children.front()._instance_serial) && samples.size() == 1u &&
                        std::abs(samples.front()._position.x - 1.0f) < 0.0001f,
                "selecting child instance serial samples actual child particles at inherited world origin");
        u32 expected_alive = state._root_diagnostics._alive;
        for (const auto &child: state._children)
            expected_alive += child._diagnostics._alive;
        Require(state._diagnostics._alive == expected_alive, "composition particle diagnostics include each live node exactly once");
        const auto held_render_snapshots = system->RenderSnapshots();
        Require(held_render_snapshots && std::any_of(held_render_snapshots->begin(), held_render_snapshots->end(),
                          [&](const auto &snapshot) { return snapshot && snapshot->_instance_serial == state._children.front()._instance_serial; }),
                "render publication carries the same child instance identity");
        bool root_finished_with_children = false;
        bool saw_grandchild = false;
        u64 maximum_spawned = state._children_spawned;
        for (u32 step = 0u; step < 80u && handle.IsValid(); ++step)
        {
            inspect(state);
            root_finished_with_children |= state._root_state == EVfxInstanceState::kFinished && !state._children.empty() &&
                                           state._state != EVfxInstanceState::kFinished;
            maximum_spawned = std::max(maximum_spawned, state._children_spawned);
            for (const auto &child: state._children)
                saw_grandchild |= child._depth == 2u && child._parent_serial > 0u && child._asset_guid == grandchild_guid &&
                                  child._source_event_id == child_complete._id;
            scenes.Tick(kStep);
        }
        Require(root_finished_with_children && saw_grandchild && maximum_spawned == 4u && !handle.IsValid(),
                "root completion waits for both child chains; each completion event dispatches once before one-shot autoDestroy");
        Require(!handle.Trigger(gameplay._id.ToString()), "autoDestroyed full Entity handle rejects Trigger");
        Require(held_render_snapshots && std::any_of(held_render_snapshots->begin(), held_render_snapshots->end(),
                    [](const auto &snapshot) { return snapshot && snapshot->_instance_serial > 0u && !snapshot->_emitters.empty(); }),
                "retained child render snapshot remains CPU-owned after producer entity retirement");
        const auto first_handle = handle;
        Require(scripts.RunString("spawn_parent(); assert(saved_vfx:pause())"), "repeat Lua spawn and pause use actual generated controls");
        handle = ScriptVfx::FromEntity(ScriptScene::CurrentScene().FindEntityByName("VfxOneShot"));
        Require(handle.IsValid() && handle._entity != first_handle._entity && !first_handle.Trigger(gameplay._id.ToString()),
                "reused Entity slot preserves full generation safety");
        scripts.GetInput().NotifyPerformed("ChildSkill");
        inspect(state);
        const u64 paused_tick = state._composition_tick;
        scenes.Tick(kStep);
        inspect(state);
        Require(state._composition_tick == paused_tick && state._pending_events == 1u && state._children.empty(),
                "paused composition may queue gameplay events but cannot dispatch or advance");
        Require(scripts.RunString("assert(saved_vfx:resume())"), "Lua resumes queued composition");
        scenes.Tick(kStep);
        inspect(state);
        Require(state._children_spawned == 1u && state._children.size() == 1u, "resume consumes pending trigger once on next fixed step");
        Require(scripts.RunString("assert(saved_vfx:stop()); assert(not saved_vfx:trigger('" + gameplay._id.ToString() + "'))"),
                "Stop drains existing nodes and rejects new gameplay dispatch");
        for (u32 step = 0u; step < 50u && handle.IsValid(); ++step)
        {
            inspect(state);
            Require(state._children_spawned == 1u && state._pending_events == 0u, "stopped composition cannot spawn completion descendants");
            scenes.Tick(kStep);
        }
        Require(!handle.IsValid(), "draining child eventually permits dedicated parent release");
        Require(scripts.RunString("spawn_parent()"), "third fresh Lua parent created");
        handle = ScriptVfx::FromEntity(ScriptScene::CurrentScene().FindEntityByName("VfxOneShot"));
        scripts.GetInput().NotifyPerformed("ChildSkill");
        scenes.Tick(kStep);
        Require(scripts.RunString("assert(saved_vfx:stop_clear())"), "StopClear uses actual Lua composition control");
        inspect(state);
        Require(state._children.empty() && state._pending_events == 0u && state._state == EVfxInstanceState::kStopped,
                "StopClear retires child ownership and pending events synchronously");
        Require(scripts.RunString("assert(saved_vfx:restart()); assert(saved_vfx:trigger('" + gameplay._id.ToString() + "'))"),
                "Restart restores fresh gameplay dispatch");
        scenes.Tick(kStep);
        inspect(state);
        Require(state._children.size() == 1u && state._children_spawned == 1u, "Restart resets event counters and creates one fresh child");
        Require(resources.Authoring().EditState(parent_guid)._revision == revision, "gameplay children never rewrite shared parent asset");
        scripts.OnSceneDestroyed(runtime);
        scenes.ExitPlayMode();
        scenes.ReleaseRetiredRuntimeScene();
        Require(!handle.Trigger(gameplay._id.ToString()) && scripts.ActiveSubscriptionCount() == 0u,
                "Scene destruction revokes child owner lifetime and semantic subscription");
        Require(scripts.RunString("assert(not saved_vfx:is_valid() and not saved_vfx:trigger('" + gameplay._id.ToString() + "'))"),
                "retained generated Lua userdata safely rejects Trigger after Scene destruction");
        Write(root / "VfxChildrenScriptSmoke-report.json", "{\"result\":\"PASS\",\"checks\":" + std::to_string(s_checks) +
              ",\"lua\":\"normal generated bindings\",\"trigger\":\"synthetic semantic ChildSkill router\",\"physical_input\":false,"
              "\"build_closure_nodes\":5,\"gpu_visual\":\"NOT_RUN\",\"player\":\"NOT_RUN\"}");
    }
}

#endif
