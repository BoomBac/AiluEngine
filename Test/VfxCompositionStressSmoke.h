#pragma once

// Included in VfxSceneSmoke's private namespace after ChildSceneSmoke; no other suite is executed.
namespace CompositionStressSmoke
{
    constexpr f32 kStep = 1.0f / 60.0f;

    VfxEffectDesc Description(u32 total, u32 emitter_count, f32 lifetime = 4.0f)
    {
        VfxEffectDesc description;
        description._emitters.clear();
        VfxParameterDesc size;
        size._name = "Stress size";
        size._type = EVfxParameterType::kFloat;
        size._default_value._type = EVfxParameterType::kFloat;
        size._default_value._value = Vector4f(1.0f, 0.0f, 0.0f, 0.0f);
        size._minimum = 0.0f;
        size._maximum = 4.0f;
        VfxParameterDesc emitting;
        emitting._name = "Stress emitting";
        emitting._type = EVfxParameterType::kBool;
        emitting._default_value._type = EVfxParameterType::kBool;
        emitting._default_value._bool_value = true;
        emitting._minimum = 0.0f;
        emitting._maximum = 1.0f;
        for (u32 index = 0u; index < emitter_count; ++index)
        {
            VfxEmitterDesc emitter;
            emitter._name = "Stress emitter " + std::to_string(index);
            emitter._space = EVfxSimulationSpace::kWorld;
            emitter._capacity = total / emitter_count;
            emitter._duration = 2.0f;
            emitter._initialize._lifetime = {lifetime, lifetime};
            emitter._initialize._speed = {0.0f, 0.0f};
            emitter._initialize._size_x = emitter._initialize._size_y = {0.1f, 0.1f};
            emitter._emission._rate = static_cast<f32>(emitter._capacity) * 1.2f;
            emitter._emission._bursts.clear();
            VfxRendererDesc trail;
            trail._type = EVfxRendererType::kTrail;
            trail._trail._max_points = 64u;
            trail._trail._point_lifetime = 2.0f;
            emitter._renderers.push_back(trail);
            size._bindings.push_back({emitter._id, EVfxParameterTarget::kSizeMultiplier});
            emitting._bindings.push_back({emitter._id, EVfxParameterTarget::kEmissionEnabled});
            description._emitters.push_back(std::move(emitter));
        }
        description._parameters = {size, emitting};
        return description;
    }

    u64 Consumers(ResourceMgr &resources, Guid asset)
    {
        return resources.GetAssetRegistry().QueryResidency(resources.GetAssetHandle<VfxAsset>(asset))
                ._counts[static_cast<size_t>(EAssetPinReason::kConsumer)];
    }

    void SetSize(ChildSceneSmoke::Fixture &fixture, const Guid &parameter)
    {
        VfxParameterValue value;
        value._type = EVfxParameterType::kFloat;
        value._value = Vector4f(2.0f, 0.0f, 0.0f, 0.0f);
        Require(fixture._system->SetParameter(fixture._scene->GetRegister(), fixture._entity, parameter, value, fixture._error),
                "stress uses typed runtime parameter control");
    }

    void CheckCapacity(ResourceMgr &resources, u32 total, u32 emitter_count, std::ofstream &csv)
    {
        std::cout << "composition capacity root=" << total << " emitters=" << emitter_count << std::endl;
        auto child = ChildSceneSmoke::Description(0.1f, 0.2f);
        child._emitters.front()._space = EVfxSimulationSpace::kWorld;
        child._emitters.front()._emission._bursts = {{0.0f, 5u}};
        child._emitters.front()._initialize._size_x = child._emitters.front()._initialize._size_y = {0.25f, 0.25f};
        VfxRendererDesc child_trail;
        child_trail._type = EVfxRendererType::kTrail;
        child_trail._trail._max_points = 16u;
        child_trail._trail._point_lifetime = 0.1f;
        child._emitters.front()._renderers.push_back(child_trail);
        const String suffix = std::to_string(total) + "_" + std::to_string(emitter_count);
        const Guid child_guid = ChildSceneSmoke::Store(resources, ("StressChild" + suffix).c_str(), child);
        auto description = Description(total, emitter_count);
        description._events = {ChildSceneSmoke::Event(EVfxEventTrigger::kGameplay, child_guid)};
        const Guid root_guid = ChildSceneSmoke::Store(resources, ("StressRoot" + suffix).c_str(), description);
        const auto revision = resources.GetAssetHandle<VfxAsset>(root_guid).GetRevision();
        {
            ChildSceneSmoke::Fixture fixture(root_guid);
            SetSize(fixture, description._parameters[0]._id);
            const auto started = std::chrono::steady_clock::now();
            for (u32 step = 1u; step <= 50u; ++step)
            {
                fixture._scene->GetRegister().GetComponent<ECS::TransformComponent>(fixture._entity)->SetLocalPosition(
                        Vector3f(static_cast<f32>(step) * 0.05f, 0.0f, 2.0f));
                fixture.Step();
            }
            const f64 elapsed_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - started).count();
            auto state = fixture.Status();
            Require(state._root_diagnostics._alive == total && state._root_diagnostics._spawned == total &&
                            state._diagnostics._dropped_spawn == 0u && state._diagnostics._invalid_particles == 0u,
                    "1k/10k/50k single or multi-emitter fills exact live capacity without spawn truncation");
            Require(fixture._system->ReservedParticleCount() == total &&
                            fixture._system->ReservedTrailPointCount() == 64u * emitter_count && state._root_diagnostics._trail_points > 0u,
                    "particle capacity and finite Trail reserve use separate real owner budgets");
            Vector<VfxParticleSample> samples;
            Require(fixture._system->Sample(fixture._scene->GetRegister(), fixture._entity, Guid::EmptyGuid(), 1u, samples, fixture._error) &&
                            samples.size() == 1u && std::abs(samples[0]._size.x - 0.2f) < 0.0001f,
                    "typed size override reaches the full-capacity root evaluator");
            VfxParameterValue emission;
            emission._type = EVfxParameterType::kBool;
            emission._bool_value = false;
            Require(fixture._system->SetParameter(fixture._scene->GetRegister(), fixture._entity, description._parameters[1]._id,
                                                 emission, fixture._error) && fixture.Trigger(description._events[0]._id),
                    "full root queues emission gate and a real child event for the next owner step boundary");
            fixture.Step();
            state = fixture.Status();
            Require(state._root_diagnostics._alive == total && state._diagnostics._alive == total + 5u && state._children.size() == 1u &&
                            state._diagnostics._dropped_spawn == 0u && fixture._system->ReservedParticleCount() == total + 8u &&
                            fixture._system->ReservedTrailPointCount() == 64u * emitter_count + 16u,
                    "full root and real child coexist within particle and Trail reserve budgets");
            Require(fixture._system->Sample(fixture._scene->GetRegister(), fixture._entity, Guid::EmptyGuid(), 1u, samples, fixture._error,
                                           true, state._children.front()._instance_serial) && samples.size() == 1u &&
                            std::abs(samples[0]._size.x - 0.25f) < 0.0001f,
                    "child typed defaults remain independent of root override at capacity");
            const auto packets = fixture._system->RenderSnapshots();
            Require(packets && ParticleCount(*packets, fixture._entity) == total + 5u && packets->size() == 2u,
                    "multi-output composition publishes each simulated particle once across root and child packets");
            csv << total << ',' << emitter_count << ',' << state._root_diagnostics._alive << ',' << state._diagnostics._alive << ','
                << fixture._system->ReservedParticleCount() << ',' << fixture._system->ReservedTrailPointCount() << ','
                << state._diagnostics._trail_points << ',' << elapsed_ms << '\n';
            csv.flush();
            fixture._system->Reset();
            Require(fixture._system->ReservedParticleCount() == 0u && fixture._system->ReservedTrailPointCount() == 0u &&
                            Consumers(resources, root_guid) == 0u && Consumers(resources, child_guid) == 0u,
                    "capacity owner Reset releases actual reservations and graph consumer pins");
        }
        Require(resources.GetAssetHandle<VfxAsset>(root_guid).GetRevision() == revision, "capacity instance parameters do not republish shared assets");
    }

    void CheckSettledLoops(ResourceMgr &resources)
    {
        auto leaf = ChildSceneSmoke::Description(0.03f, 0.05f);
        VfxRendererDesc trail;
        trail._type = EVfxRendererType::kTrail;
        trail._trail._point_lifetime = 0.05f;
        trail._trail._max_points = 16u;
        leaf._emitters.front()._renderers.push_back(trail);
        const Guid child_a = ChildSceneSmoke::Store(resources, "StressCycleChildA", leaf);
        const Guid child_b = ChildSceneSmoke::Store(resources, "StressCycleChildB", leaf);
        auto parent = Description(32u, 1u, 0.1f);
        parent._emitters.front()._duration = 0.05f;
        parent._emitters.front()._emission._rate = 0.0f;
        parent._emitters.front()._emission._bursts = {{0.0f, 2u}};
        parent._emitters.front()._renderers.back()._trail._point_lifetime = 0.05f;
        parent._events = {ChildSceneSmoke::Event(EVfxEventTrigger::kGameplay, child_a)};
        const Guid root_a = ChildSceneSmoke::Store(resources, "StressCycleRootA", parent);
        auto alternate = parent;
        alternate._emitters.front()._capacity = 16u;
        alternate._emitters.front()._renderers.back()._trail._max_points = 32u;
        alternate._events = {ChildSceneSmoke::Event(EVfxEventTrigger::kGameplay, child_b)};
        const Guid root_b = ChildSceneSmoke::Store(resources, "StressCycleRootB", alternate);
        const auto no_pins = [&]
        {
            return Consumers(resources, root_a) == 0u && Consumers(resources, root_b) == 0u &&
                   Consumers(resources, child_a) == 0u && Consumers(resources, child_b) == 0u;
        };
        Require(no_pins(), "settled loop begins with zero actual consumer pins");
        for (u32 cycle = 0u; cycle < 8u; ++cycle)
        {
            std::weak_ptr<SceneManagement::Scene> weak_scene;
            std::weak_ptr<const Render::VfxCpuRenderSnapshot> weak_packet;
            {
                ChildSceneSmoke::Fixture fixture(root_a);
                weak_scene = fixture._scene;
                const auto entity_count = fixture._scene->GetRegister().EntityNum();
                fixture.Step(0.0f);
                Require(fixture.Trigger(parent._events[0]._id), "settled cycle queues child");
                fixture.Step();
                auto retained = fixture._system->RenderSnapshots();
                Require(retained && retained->size() == 2u && Consumers(resources, root_a) == 1u && Consumers(resources, child_a) == 1u &&
                                fixture._scene->GetRegister().EntityNum() == entity_count,
                        "one composition consumer pins its root graph without per-particle or child Entities");
                weak_packet = retained->back();
                const u64 tick = fixture.Status()._composition_tick;
                Require(fixture.Control(ECS::EVfxPlaybackAction::kPause) && fixture.Trigger(parent._events[0]._id) &&
                                fixture.Control(ECS::EVfxPlaybackAction::kStopEmitting), "paused Stop cancels queued children");
                fixture.Step();
                Require(fixture.Status()._composition_tick == tick && fixture.Status()._pending_events == 0u,
                        "paused Stop remains frozen until explicit resume");
                Require(fixture.Control(ECS::EVfxPlaybackAction::kPlay), "explicit Play resumes draining composition");
                for (u32 step = 0u; step < 12u; ++step)
                    fixture.Step();
                Require(fixture.Status()._state == EVfxInstanceState::kFinished && fixture.Status()._children.empty() &&
                                fixture._system->ReservedParticleCount() == 32u && fixture._system->ReservedTrailPointCount() == 64u,
                        "drain retires child budgets while reusable root storage remains owned");
                Require(fixture.Control(ECS::EVfxPlaybackAction::kRestart) && fixture.Trigger(parent._events[0]._id),
                        "restart creates fresh bounded owner play");
                fixture.Step();
                Require(fixture.Control(ECS::EVfxPlaybackAction::kStopAndClear) && fixture.Status()._children.empty() &&
                                fixture._system->ReservedParticleCount() == 32u && fixture._system->ReservedTrailPointCount() == 64u,
                        "StopClear clears children and keeps reusable root capacity rather than pretending to free it");
                fixture._scene->GetRegister().GetComponent<ECS::VfxComponent>(fixture._entity)->_asset_guid = root_b;
                fixture.Step(0.0f);
                Require(Consumers(resources, root_a) == 0u && Consumers(resources, child_a) == 0u &&
                                Consumers(resources, root_b) == 1u && Consumers(resources, child_b) == 1u &&
                                fixture._system->ReservedParticleCount() == 16u && fixture._system->ReservedTrailPointCount() == 32u,
                        "asset rebind replaces exact whole-graph pins and capacity reservations");
                Require(fixture.Control(ECS::EVfxPlaybackAction::kPlay) && fixture.Trigger(alternate._events[0]._id), "rebound owner can create its own child");
                fixture.Step();
                fixture._scene->GetRegister().RemoveComponent<ECS::VfxComponent>(fixture._entity);
                fixture.Step(0.0f);
                Require(no_pins() && fixture._system->ReservedParticleCount() == 0u && fixture._system->ReservedTrailPointCount() == 0u &&
                                fixture._system->RenderSnapshots()->empty(), "component removal releases actual graph pins and published ownership");
                Require(!weak_packet.expired() && ParticleCount(*retained, fixture._entity) == 3u,
                        "immutable retained composition packet survives producer component release");
                retained.reset();
                Require(weak_packet.expired(), "CPU packet owner releases when its last retained consumer leaves");
                auto &component = fixture._scene->GetRegister().AddComponent<ECS::VfxComponent>(fixture._entity);
                component._asset_guid = root_a;
                component._play_on_awake = false;
                Require(fixture.Control(ECS::EVfxPlaybackAction::kPlay), "same full Entity can reattach a VFX component");
                fixture.Step();
                fixture._system->Reset();
                fixture.Step(0.0f);
                Require(no_pins() && fixture._system->ReservedParticleCount() == 0u && fixture._system->ReservedTrailPointCount() == 0u,
                        "Reset plus settled zero update cannot retain pins or restart manual-only component");
            }
            Require(weak_scene.expired() && no_pins(), "Scene destruction leaves no Scene owner or VFX consumer pins");
        }
    }

    void Run(ResourceMgr &resources, const fs::path &root)
    {
        std::ofstream csv(root / "composition-capacity.csv", std::ios::binary);
        csv << "root_capacity,emitters,root_alive,composition_alive,reserved_particles,reserved_trail_points,live_trail_points,debug_fill_ms\n";
        for (const u32 total: {1000u, 10000u, 50000u})
            for (const u32 emitters: {1u, 4u})
                CheckCapacity(resources, total, emitters, csv);
        Require(csv.good(), "write capacity observations to isolated artifact CSV");
        CheckSettledLoops(resources);
        std::ofstream report(root / "VfxCompositionStressSmoke-report.json", std::ios::binary);
        report << "{\"status\":\"PASS\",\"suite\":\"composition-only\",\"cpu_only\":true,\"capacity_cases\":6,"
                  "\"root_counts\":[1000,10000,50000],\"emitter_counts\":[1,4],\"settled_cycles\":8,"
                  "\"actual_consumer_pins_and_reserves\":true,\"weak_scene_and_packet_release\":true,"
                  "\"debug_timing\":\"diagnostic only; not Release p50 or GPU timing\","
                  "\"limits\":\"logical reserve/pin/owner checks; not whole-process or physical GPU allocation leak proof\"}";
        Require(report.good(), "write focused composition stress report");
    }
}
