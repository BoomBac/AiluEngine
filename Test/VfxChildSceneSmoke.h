#pragma once

// Included inside VfxSceneSmoke's private namespace; shares its production setup and assertion helpers.
namespace ChildSceneSmoke
{
    constexpr f32 kChildStep = 1.0f / 60.0f;

    VfxEffectDesc Description(f32 duration, f32 lifetime, bool burst = true)
    {
        VfxEffectDesc description;
        auto &emitter = description._emitters.front();
        emitter._capacity = 8u;
        emitter._duration = duration;
        emitter._emission._rate = 0.0f;
        emitter._emission._bursts.clear();
        if (burst)
            emitter._emission._bursts.push_back({0.0f, 1u});
        emitter._initialize._speed = {0.0f, 0.0f};
        emitter._initialize._lifetime = {lifetime, lifetime};
        emitter._initialize._size_x = {1.0f, 1.0f};
        emitter._initialize._size_y = {1.0f, 1.0f};
        return description;
    }

    VfxEventDesc Event(EVfxEventTrigger trigger, const Guid &child, const Guid &emitter = Guid::EmptyGuid())
    {
        VfxEventDesc event;
        event._trigger = trigger;
        event._child_asset_guid = child;
        event._source_emitter_id = emitter;
        return event;
    }

    Guid Store(ResourceMgr &resources, const char *name, const VfxEffectDesc &description)
    {
        VfxCodecResult validation;
        Require(ValidateVfxEffect(description, &validation), "child fixture passes the production codec");
        auto asset = MakeRef<VfxAsset>(name);
        asset->SetDescription(description);
        const auto created = resources.Authoring().CreateAndSave(String("project://Vfx/") + name + ".alasset", asset);
        Require(created._success, "child fixture saves through the production asset handler");
        return created._guid;
    }

    struct Fixture
    {
        Ref<SceneManagement::Scene> _scene;
        ECS::VfxSystem *_system = nullptr;
        ECS::Entity _entity = ECS::kInvalidEntity;
        String _error;

        explicit Fixture(const Guid &asset_guid)
        {
            _scene = MakeRef<SceneManagement::Scene>("ChildCompositionCpu", false);
            auto &registry = _scene->GetRegister();
            _system = registry.GetSystem<ECS::VfxSystem>();
            _entity = _scene->AddObject("OwnedEffect");
            auto &component = registry.AddComponent<ECS::VfxComponent>(_entity);
            component._asset_guid = asset_guid;
            component._play_on_awake = false;
            registry.ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
            Require(_system->Control(registry, _entity, ECS::EVfxPlaybackAction::kPlay, _error), "composition owner starts through production control");
        }

        ~Fixture()
        {
            SceneManagement::SceneShutdownContext shutdown;
            _scene->Shutdown(shutdown);
        }

        void Step(f32 delta = kChildStep)
        {
            auto &registry = _scene->GetRegister();
            registry.ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
            _system->Update(registry, delta);
        }

        ECS::VfxRuntimeSnapshot Status() const
        {
            return Inspect(*_system, *_scene, _entity);
        }

        bool Control(ECS::EVfxPlaybackAction action)
        {
            return _system->Control(_scene->GetRegister(), _entity, action, _error);
        }

        bool Trigger(const Guid &id)
        {
            return _system->Trigger(_scene->GetRegister(), _entity, id, _error);
        }

        Vector<VfxParticleSample> Samples(u64 serial)
        {
            Vector<VfxParticleSample> samples;
            Require(_system->Sample(_scene->GetRegister(), _entity, Guid::EmptyGuid(), 16u, samples, _error, true, serial),
                    "owned child samples resolve by stable node serial");
            return samples;
        }
    };

    void CheckNaturalEvents(ResourceMgr &resources)
    {
        const auto child_description = Description(0.2f, 0.2f);
        const Guid child = Store(resources, "NaturalChild", child_description);
        auto parent = Description(kChildStep, kChildStep);
        const Guid emitter = parent._emitters.front()._id;
        parent._events = {Event(EVfxEventTrigger::kParticleBirth, child, emitter), Event(EVfxEventTrigger::kParticleDeath, child, emitter),
                          Event(EVfxEventTrigger::kEmitterComplete, child, emitter), Event(EVfxEventTrigger::kEffectComplete, child)};
        const Guid guid = Store(resources, "NaturalParent", parent);
        Fixture single(guid), chunked(guid);
        const u64 entity_count = single._scene->GetRegister().EntityNum();
        single.Step(0.0f);
        Require(single.Status()._pending_events == 1u && single.Status()._children.empty() && single.Status()._diagnostics._tick == 0u,
                "zero-time particle birth queues a child without recursive same-boundary dispatch");
        single.Step(0.0f);
        Require(single.Status()._pending_events == 1u, "repeated zero-clock preparation does not duplicate birth events");
        single.Step();
        auto state = single.Status();
        Require(state._children.size() == 1u && state._children_spawned == 1u && state._pending_events == 3u &&
                        state._root_state == EVfxInstanceState::kFinished && state._state == EVfxInstanceState::kDraining,
                "root death/emitter/effect completion enqueue independently while first child drains");
        single.Step();
        chunked.Step(kChildStep * 2.0f);
        state = single.Status();
        const auto batched = chunked.Status();
        Require(state._children.size() == 4u && state._children_spawned == 4u && state._pending_events == 0u &&
                        state._composition_tick == 2u && state._root_diagnostics._tick == 1u && state._diagnostics._alive == 4u,
                "root Finished does not truncate next-step children or aggregate alive counts");
        Require(batched._children.size() == state._children.size() && batched._composition_tick == state._composition_tick &&
                        batched._diagnostics._spawned == state._diagnostics._spawned && batched._pending_events == state._pending_events,
                "one multi-step owner update matches separate fixed-step dispatch");
        for (size_t index = 0u; index < state._children.size(); ++index)
        {
            const auto &first = state._children[index];
            const auto &second = batched._children[index];
            Require(first._instance_serial == second._instance_serial && first._source_event_id == second._source_event_id &&
                            first._simulation_time == second._simulation_time && single.Samples(first._instance_serial).front()._stable_id ==
                            chunked.Samples(second._instance_serial).front()._stable_id,
                    "stable child source/order/age/particle identity does not depend on frame chunking");
        }
        Require(single.Control(ECS::EVfxPlaybackAction::kPlay), "Play is idempotent while root is finished but its children are draining");
        single.Step(0.0f);
        Require(single.Status()._root_state == EVfxInstanceState::kFinished && single.Status()._root_diagnostics._spawned == 1u &&
                        single.Status()._children_spawned == 4u && single.Status()._pending_events == 0u && single.Status()._composition_tick == 2u,
                "Play cannot restart a finished root inside a still-live composition");
        Require(single.Control(ECS::EVfxPlaybackAction::kPause) && single.Control(ECS::EVfxPlaybackAction::kPlay),
                "Play on a paused composition resumes the whole saved state");
        single.Step(0.0f);
        Require(single.Status()._state == EVfxInstanceState::kDraining && single.Status()._root_state == EVfxInstanceState::kFinished &&
                        single.Status()._children_spawned == 4u && single.Status()._composition_tick == 2u,
                "Pause to Play does not duplicate zero-time births or rearm completion events");
        Require(single._scene->GetRegister().EntityNum() == entity_count && single._system->ReservedParticleCount() == 40u,
                "four child instances reserve bounded simulator storage without creating ECS entities");
        const auto borrowed = single._system->RenderSnapshots();
        Require(ParticleCount(*borrowed, single._entity) == 4u, "immutable published output contains each child once");
        for (u32 step = 0u; step < 20u; ++step)
            single.Step();
        state = single.Status();
        Require(state._state == EVfxInstanceState::kFinished && state._children.empty() && state._children_retired == 4u &&
                        state._diagnostics._spawned == 5u && state._diagnostics._died == 5u &&
                        single._system->ReservedParticleCount() == 8u && state._diagnostics._alive == 0u,
                "finished children retire once, return reservations and retain cumulative counters");
        Require(ParticleCount(*borrowed, single._entity) == 4u, "borrowed child render packets survive owner retirement unchanged");
        Vector<VfxParticleSample> stale;
        Require(!single._system->Sample(single._scene->GetRegister(), single._entity, Guid::EmptyGuid(), 8u, stale, single._error, true, 1u) &&
                        single._error == "child_instance_not_found", "retired node serials never alias a reused live child");
    }

    void CheckEmptyAwakeCompletion(ResourceMgr &resources)
    {
        const Guid leaf = Store(resources, "EmptyAwakeChild", Description(kChildStep * 2.0f, kChildStep * 2.0f));
        for (u32 disabled = 0u; disabled < 2u; ++disabled)
        {
            auto parent = Description(kChildStep, kChildStep);
            if (disabled != 0u)
                parent._emitters.front()._enabled = false;
            else
                parent._emitters.clear();
            parent._events = {Event(EVfxEventTrigger::kEffectComplete, leaf)};
            const Guid guid = Store(resources, disabled ? "DisabledAwakeParent" : "EmptyAwakeParent", parent);
            {
                Fixture paused(guid);
                Require(paused.Control(ECS::EVfxPlaybackAction::kPause), "empty composition can pause before its first completion boundary");
                paused.Step(0.25f);
                Require(paused.Status()._pending_events == 0u && paused.Status()._root_diagnostics._events_generated == 0u &&
                                paused.Status()._composition_tick == 0u, "whole-owner Pause defers empty-core initial completion as well as dispatch");
                Require(paused.Control(ECS::EVfxPlaybackAction::kPlay), "Play resumes a pre-boundary empty composition");
                paused.Step(0.0f);
                Require(paused.Status()._pending_events == 1u && paused.Status()._root_diagnostics._events_generated == 1u,
                        "resumed empty root produces exactly one initial completion event");
            }
            auto scene = MakeRef<SceneManagement::Scene>("AwakeCompletionCpu", false);
            auto &registry = scene->GetRegister();
            const auto entity = scene->AddObject("DedicatedAwakeOwner");
            auto &component = registry.AddComponent<ECS::VfxComponent>(entity);
            component._asset_guid = guid;
            component._play_on_awake = true;
            component._auto_destroy = true;
            auto *system = registry.GetSystem<ECS::VfxSystem>();
            system->SetRuntimeScene(true);
            system->SetAutoDestroyAllowed(true);
            registry.ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
            system->Update(registry, 0.0f);
            auto state = Inspect(*system, *scene, entity);
            Require(state._root_state == EVfxInstanceState::kFinished && state._state == EVfxInstanceState::kDraining &&
                            state._pending_events == 1u && state._children.empty() && !scene->IsEntityPendingDelete(entity),
                    "PlayOnAwake initializes empty/disabled roots before judging completion or queuing AutoDestroy");
            system->Update(registry, kChildStep);
            state = Inspect(*system, *scene, entity);
            Require(state._children_spawned == 1u && state._children.size() == 1u && !scene->IsEntityPendingDelete(entity),
                    "initial effect completion creates its child on the next explicit fixed step");
            for (u32 step = 0u; step < 4u && !scene->IsEntityPendingDelete(entity); ++step)
                system->Update(registry, kChildStep);
            Require(scene->IsEntityPendingDelete(entity) && Inspect(*system, *scene, entity)._state == EVfxInstanceState::kFinished &&
                            system->ReservedParticleCount() == 0u,
                    "dedicated owner AutoDestroy waits until its only completion child has fully drained");
            SceneManagement::SceneShutdownContext shutdown;
            scene->Shutdown(shutdown);
        }
    }

    void CheckNestedLifetime(ResourceMgr &resources)
    {
        const Guid leaf = Store(resources, "NestedLeaf", Description(kChildStep * 3.0f, kChildStep * 3.0f));
        auto child = Description(kChildStep, kChildStep);
        child._events = {Event(EVfxEventTrigger::kEffectComplete, leaf)};
        const Guid child_guid = Store(resources, "NestedChild", child);
        auto parent = Description(kChildStep, kChildStep);
        parent._events = {Event(EVfxEventTrigger::kEffectComplete, child_guid)};
        Fixture fixture(Store(resources, "NestedParent", parent));
        fixture.Step();
        Require(fixture.Status()._children.empty() && fixture.Status()._pending_events == 1u,
                "root completion waits until the next explicit owner step");
        fixture.Step();
        auto state = fixture.Status();
        Require(state._children.size() == 1u && state._children.front()._state == EVfxInstanceState::kFinished && state._pending_events == 1u,
                "finished child remains owned while its completion event still references its source");
        fixture.Step();
        state = fixture.Status();
        Require(state._children.size() == 2u && state._children[1]._depth == 2u &&
                        state._children[1]._parent_serial == state._children[0]._instance_serial && fixture._system->ReservedParticleCount() == 24u,
                "flat owned slots retain completed ancestors until their live descendants retire");
        for (u32 step = 0u; step < 5u; ++step)
            fixture.Step();
        state = fixture.Status();
        Require(state._children.empty() && state._children_retired == 2u && state._state == EVfxInstanceState::kFinished &&
                        fixture._system->ReservedParticleCount() == 8u, "leaf retirement releases the entire completed owner chain without recursion");
    }

    void CheckGameplayAndControls(ResourceMgr &resources)
    {
        const Guid child = Store(resources, "GameplayChild", Description(0.2f, 0.2f));
        auto parent = Description(1.0f, 1.0f, false);
        parent._events = {Event(EVfxEventTrigger::kGameplay, child)};
        const auto trigger = parent._events.front()._id;
        const Guid guid = Store(resources, "GameplayParent", parent);
        Fixture fixture(guid);
        Require(!fixture.Trigger(Guid::Generate()) && fixture._error == "event_not_found", "undeclared gameplay triggers are rejected");
        Require(fixture.Control(ECS::EVfxPlaybackAction::kPause), "composition can pause before its initial zero-time boundary");
        auto *transform = fixture._scene->GetRegister().GetComponent<ECS::TransformComponent>(fixture._entity);
        Require(transform->SetLocalPosition(Vector3f(5.0f, 0.0f, 0.0f)) && fixture.Trigger(trigger),
                "gameplay callback queues safely while Transform world data is dirty");
        fixture.Step(0.25f);
        Require(fixture.Status()._pending_events == 1u && fixture.Status()._children.empty() && fixture.Status()._composition_tick == 0u,
                "Pause freezes both pending dispatch and composition clock without accumulating time");
        Require(fixture.Control(ECS::EVfxPlaybackAction::kResume), "composition resumes its saved state");
        fixture.Step();
        auto state = fixture.Status();
        Require(state._children.size() == 1u && state._composition_tick == 1u &&
                        std::abs(fixture.Samples(state._children.front()._instance_serial).front()._position.x - 5.0f) < 1e-6f,
                "next-step gameplay dispatch samples the updated root world origin exactly once");
        Require(fixture.Trigger(trigger) && fixture.Control(ECS::EVfxPlaybackAction::kStopEmitting), "StopEmitting closes dispatch and clears pending events");
        state = fixture.Status();
        Require(!state._dispatch_enabled && state._pending_events == 0u && !fixture.Trigger(trigger) && fixture._error == "event_dispatch_stopped",
                "stopped composition refuses new explicit child events");
        for (u32 step = 0u; step < 20u; ++step)
            fixture.Step();
        Require(fixture.Status()._state == EVfxInstanceState::kFinished && fixture.Status()._children_spawned == 1u,
                "existing children drain after StopEmitting without replacement descendants");
        Require(fixture.Control(ECS::EVfxPlaybackAction::kRestart) && fixture.Trigger(trigger), "Restart opens a fresh deterministic composition");
        fixture.Step();
        Require(fixture.Status()._children_spawned == 1u && fixture.Status()._children.front()._instance_serial == 1u,
                "Restart resets owner clock/serial/counters while preserving the same asset graph");
        const auto borrowed = fixture._system->RenderSnapshots();
        Require(fixture.Control(ECS::EVfxPlaybackAction::kStopAndClear) && fixture.Status()._children.empty() &&
                        fixture.Status()._pending_events == 0u && fixture._system->ReservedParticleCount() == 8u &&
                        fixture._system->RenderSnapshots()->empty() && ParticleCount(*borrowed, fixture._entity) == 1u,
                "StopClear releases child ownership/output immediately without changing borrowed value snapshots");
    }

    void CheckBudgetsAndRemoval(ResourceMgr &resources)
    {
        const Guid child = Store(resources, "BudgetChild", Description(1.0f, 1.0f));
        auto parent = Description(1.0f, 1.0f, false);
        parent._events = {Event(EVfxEventTrigger::kGameplay, child)};
        const auto trigger = parent._events.front()._id;
        const Guid guid = Store(resources, "BudgetParent", parent);
        Fixture reserved(guid);
        reserved._system->SetReservedParticleBudget(8u);
        Require(reserved.Trigger(trigger), "an event may queue before its future child reservation can be evaluated");
        reserved.Step();
        auto state = reserved.Status();
        Require(state._children.empty() && state._dropped_events == 1u && state._last_event_error_code == "child_reserve_budget_exceeded" &&
                        reserved._system->ReservedParticleCount() == 8u,
                "failed child admission records its reason and does not partially charge Scene capacity");
        Fixture bounded(guid);
        for (u32 event = 0u; event < 512u; ++event)
            Require(bounded.Trigger(trigger), "bounded gameplay pending queue accepts its declared capacity");
        Require(!bounded.Trigger(trigger) && bounded._error == "event_pending_budget_exceeded" && bounded.Status()._pending_events == 512u,
                "pending overflow rejects synchronously without growing the queue");
        const auto entities = bounded._scene->GetRegister().EntityNum();
        bounded.Step();
        state = bounded.Status();
        Require(state._children.size() == 64u && state._children_spawned == 64u && state._pending_events == 0u && state._dropped_events == 449u &&
                        bounded._system->ReservedParticleCount() == 520u && bounded._scene->GetRegister().EntityNum() == entities,
                "root event/instance budgets bound work and memory with deterministic rejection counts and no child entities");
        bounded._scene->GetRegister().SetComponentEnabled<ECS::VfxComponent>(bounded._entity, false);
        bounded.Step(0.0f);
        Require(bounded._system->ReservedParticleCount() == 0u && bounded._system->RenderSnapshots()->empty(),
                "disabling the root releases all owned descendants and reservations");
        bounded._scene->GetRegister().SetComponentEnabled<ECS::VfxComponent>(bounded._entity, true);
        Require(bounded.Control(ECS::EVfxPlaybackAction::kPlay) && bounded.Trigger(trigger), "disabled roots can explicitly start a fresh owned tree");
        bounded.Step();
        bounded._scene->RemoveObject(bounded._entity);
        Require(!bounded.Trigger(trigger) && bounded._error == "stale_entity", "pending-delete root refuses new child events before flush");
        bounded.Step(0.0f);
        Require(bounded._system->ReservedParticleCount() == 0u, "pending removal retires the complete owned tree at the Scene boundary");
        reserved._system->Reset();
        Require(reserved._system->ReservedParticleCount() == 0u && reserved._system->ReservedTrailPointCount() == 0u &&
                        reserved._system->RenderSnapshots()->empty(), "Reset releases root and child capacity together");
    }

    void CheckRevisionAndSeed(ResourceMgr &resources)
    {
        auto child = Description(1.0f, 1.0f);
        child._emitters.front()._initialize._speed = {1.0f, 2.0f};
        child._emitters.front()._initialize._size_x = {0.5f, 1.5f};
        child._emitters.front()._initialize._shape._type = EVfxShape::kBox;
        child._emitters.front()._initialize._shape._size = Vector3f(1.0f);
        const Guid child_guid = Store(resources, "SeedChild", child);
        auto parent = Description(2.0f, 1.0f, false);
        parent._events = {Event(EVfxEventTrigger::kGameplay, child_guid)};
        VfxParameterDesc size;
        size._name = "Size";
        size._minimum = 0.0f;
        size._maximum = 4.0f;
        size._bindings = {{parent._emitters.front()._id, EVfxParameterTarget::kSizeMultiplier}};
        parent._parameters = {size};
        const Guid guid = Store(resources, "SeedParent", parent);
        Fixture dropped(guid), accepted(guid);
        dropped._system->SetReservedParticleBudget(8u);
        Require(dropped.Trigger(parent._events.front()._id) && accepted.Trigger(parent._events.front()._id),
                "same-seed owners queue the same first explicit event");
        dropped.Step();
        accepted.Step();
        dropped._system->SetReservedParticleBudget(24u);
        Require(dropped.Trigger(parent._events.front()._id) && accepted.Trigger(parent._events.front()._id),
                "same source serial is retained after one owner's earlier budget drop");
        dropped.Step();
        accepted.Step();
        const auto first = dropped.Samples(1u).front(), second = accepted.Samples(2u).front();
        Require(first._position == second._position && first._velocity == second._velocity && first._size == second._size,
                "child random samples depend on source event identity, never admitted child slot/serial or prior budget rejection");
        const u64 child_revision = resources.GetAssetHandle<VfxAsset>(child_guid).GetRevision();
        RequireSuccessfulPublication(resources, child_guid, child._seed + 7u);
        Vector<ECS::VfxPinnedAssetSnapshot> pinned;
        Require(accepted._system->CopyPinnedAssets(accepted._entity, pinned, accepted._error) && pinned.size() == 2u &&
                        pinned[1]._snapshot_revision == child_revision && pinned[1]._asset_snapshot->GetDescription()._seed == child._seed,
                "Scene playback keeps exact child asset versions across external child publication");
        VfxParameterValue override_value;
        override_value._value = Vector4f(2.0f);
        Require(accepted._system->SetParameter(accepted._scene->GetRegister(), accepted._entity, size._id, override_value, accepted._error),
                "composition retains root typed-instance parameter controls");
        accepted.Step();
        Require(accepted.Control(ECS::EVfxPlaybackAction::kRestart) && accepted.Status()._children.empty() &&
                        accepted.Status()._parameters.front()._value._value.x == 2.0f &&
                        accepted._system->CopyPinnedAssets(accepted._entity, pinned, accepted._error) &&
                        pinned[1]._snapshot_revision > child_revision,
                "Scene Restart clears descendants, preserves root overrides and repins the latest child graph");
        Require(accepted.Trigger(parent._events.front()._id), "restarted owner can dispatch its repinned child");
        accepted.Step();
        const auto borrowed = accepted._system->RenderSnapshots();
        RequireSuccessfulPublication(resources, guid, parent._seed + 1u);
        accepted.Step(0.0f);
        const auto state = accepted.Status();
        Require(state._children.empty() && state._children_spawned == 0u && state._pending_events == 0u &&
                        state._parameters.front()._value._value.x == 1.0f && !state._parameters.front()._overridden &&
                        accepted._system->ReservedParticleCount() == 8u && ParticleCount(*borrowed, accepted._entity) == 1u,
                "root revision rebuild retires the entire old tree and ephemeral overrides while old output packets stay immutable");
    }

    void CheckTrailAndClockBudgets(ResourceMgr &resources)
    {
        auto trail_child = Description(0.2f, 0.2f, false);
        auto &trail = trail_child._emitters.front()._renderers.front();
        trail._type = EVfxRendererType::kTrail;
        trail._trail._max_points = 8u;
        const Guid trail_guid = Store(resources, "TrailBudgetChild", trail_child);
        auto parent = Description(10.0f, 1.0f, false);
        parent._events = {Event(EVfxEventTrigger::kGameplay, trail_guid)};
        const Guid guid = Store(resources, "TrailBudgetParent", parent);
        Fixture fixture(guid);
        fixture._system->SetReservedTrailPointBudget(0u);
        Require(fixture.Trigger(parent._events.front()._id), "Trail child request queues without immediate resource allocation");
        fixture.Step();
        Require(fixture.Status()._children.empty() && fixture._system->ReservedTrailPointCount() == 0u &&
                        fixture._system->ReservedParticleCount() == 8u && fixture.Status()._last_event_error_code == "child_reserve_budget_exceeded",
                "Trail reservation failure charges neither particle nor Trail capacity");
        fixture._system->SetReservedTrailPointBudget(8u);
        Require(fixture.Trigger(parent._events.front()._id), "Trail reservation can be retried after owner budget changes");
        fixture.Step();
        Require(fixture.Status()._children.size() == 1u && fixture.Status()._diagnostics._alive == 0u &&
                        fixture.Status()._diagnostics._trail_points == 1u && fixture._system->ReservedTrailPointCount() == 8u,
                "Trail-only child contributes live points and independent Scene reservations without fake particles");
        Require(fixture.Control(ECS::EVfxPlaybackAction::kStopAndClear) && fixture._system->ReservedTrailPointCount() == 0u,
                "StopClear returns all owned child Trail capacity");
        Fixture bounded_clock(guid);
        VfxInstance reference(MakeRef<VfxEffectDesc>(parent));
        Require(reference.Play() && reference.Advance(1.0f), "reference fixed-step clock accepts the same input frame");
        bounded_clock.Step(1.0f);
        const auto state = bounded_clock.Status();
        Require(state._composition_tick == 8u && state._root_diagnostics._tick == 8u &&
                        state._diagnostics._budget_dropped_steps == reference.Diagnostics()._budget_dropped_steps &&
                        state._diagnostics._dropped_time == reference.Diagnostics()._dropped_time,
                "composition outer clock preserves production frame clamp/step budget and dropped-time diagnostics exactly");
    }

    void CheckInheritedPreviewFilter(ResourceMgr &resources)
    {
        const Guid leaf = Store(resources, "FilterLeaf", Description(1.0f, 1.0f));
        auto child = Description(1.0f, 1.0f);
        child._events = {Event(EVfxEventTrigger::kParticleBirth, leaf, child._emitters.front()._id)};
        const Guid child_guid = Store(resources, "FilterChild", child);
        auto parent = Description(1.0f, 1.0f);
        auto second = parent._emitters.front();
        second._id = Guid::Generate();
        parent._emitters.push_back(second);
        const Guid first_emitter = parent._emitters[0]._id, second_emitter = parent._emitters[1]._id;
        parent._events = {Event(EVfxEventTrigger::kParticleBirth, child_guid, first_emitter),
                          Event(EVfxEventTrigger::kParticleBirth, child_guid, second_emitter), Event(EVfxEventTrigger::kGameplay, child_guid)};
        const Guid guid = Store(resources, "FilterParent", parent);
        Fixture fixture(guid);
        VfxSimulationConfig config;
        config._max_steps_per_advance = 1u;
        const auto root_handle = resources.GetAssetHandle<VfxAsset>(guid);
        Require(fixture._system->BindPreview(fixture._scene->GetRegister(), fixture._entity, root_handle.Resolve(),
                    resources.Authoring().EditState(guid)._revision, root_handle.GetRevision(), config, false, 0u, fixture._error) &&
                        fixture.Trigger(parent._events.back()._id) && fixture._system->StepPreview(fixture._entity, 2u, 2u, fixture._error),
                "Preview creates A/B/global children and their next-step descendants through the common owner");
        fixture._scene->PrepareForRender();
        const auto state = fixture.Status();
        Require(state._children.size() == 6u && state._diagnostics._alive == 8u && ParticleCount(*fixture._system->RenderSnapshots(), fixture._entity) == 8u,
                "unfiltered composition publishes two root particles and six child particles exactly once");
        u32 from_first = 0u, from_second = 0u, global = 0u;
        for (const auto &node: state._children)
        {
            from_first += node._root_source_emitter_id == first_emitter ? 1u : 0u;
            from_second += node._root_source_emitter_id == second_emitter ? 1u : 0u;
            global += node._root_source_emitter_id.IsEmpty() ? 1u : 0u;
        }
        Require(from_first == 2u && from_second == 2u && global == 2u, "descendants retain the original root emitter source identity");
        Require(fixture._system->SetPreviewRendererFilter(fixture._entity, {first_emitter}, fixture._error) &&
                        ParticleCount(*fixture._system->RenderSnapshots(), fixture._entity) == 5u,
                "Solo A hides B and its descendants while keeping global gameplay descendants visible");
        Require(fixture._system->SetPreviewRendererFilter(fixture._entity, {second_emitter}, fixture._error) &&
                        ParticleCount(*fixture._system->RenderSnapshots(), fixture._entity) == 5u &&
                        fixture.Status()._composition_tick == state._composition_tick && fixture.Status()._children.size() == 6u,
                "Solo B changes only published output, never event dispatch or simulation state");
        Require(fixture._system->SetPreviewRendererFilter(fixture._entity, {}, fixture._error) &&
                        ParticleCount(*fixture._system->RenderSnapshots(), fixture._entity) == 8u,
                "clearing the root filter restores all pinned node outputs without restarting simulation");
    }

    void CheckPinnedPreview(ResourceMgr &resources)
    {
        auto child = Description(0.2f, 0.2f);
        const Guid child_guid = Store(resources, "PreviewChild", child);
        auto parent = Description(1.0f, 1.0f, false);
        parent._events = {Event(EVfxEventTrigger::kGameplay, child_guid)};
        const Guid guid = Store(resources, "PreviewParent", parent);
        Fixture fixture(guid);
        VfxSimulationConfig config;
        config._max_steps_per_advance = 1u;
        const auto root_handle = resources.GetAssetHandle<VfxAsset>(guid);
        Require(fixture._system->BindPreview(fixture._scene->GetRegister(), fixture._entity, root_handle.Resolve(),
                    resources.Authoring().EditState(guid)._revision, root_handle.GetRevision(), config, false, 0u, fixture._error),
                "Preview pins the same bounded child composition owner");
        Vector<ECS::VfxPinnedAssetSnapshot> pinned;
        Require(fixture._system->CopyPinnedAssets(fixture._entity, pinned, fixture._error) && pinned.size() == 2u,
                "Preview exposes exact root plus full child-asset closure snapshots");
        const u64 old_child_revision = resources.GetAssetHandle<VfxAsset>(child_guid).GetRevision();
        RequireSuccessfulPublication(resources, child_guid, child._seed + 1u);
        Require(fixture._system->RestartPreview(fixture._scene->GetRegister(), fixture._entity, fixture._error) &&
                        fixture._system->CopyPinnedAssets(fixture._entity, pinned, fixture._error) &&
                        pinned[1]._snapshot_revision == old_child_revision && pinned[1]._asset_snapshot->GetDescription()._seed == child._seed,
                "Preview restart/backward replay retains session-pinned child versions after external publication");
        Require(fixture.Trigger(parent._events.front()._id) && fixture._system->StepPreview(fixture._entity, 1u, 1u, fixture._error,
                    Matrix4x4f::Identity(), Vector3f(1.0f, 0.0f, 0.0f)), "Preview dispatch uses the same per-step owner clock");
        fixture._scene->PrepareForRender();
        auto state = fixture.Status();
        Require(state._children.size() == 1u && state._composition_tick == 1u && state._state == EVfxInstanceState::kPaused &&
                        std::abs(fixture.Samples(state._children.front()._instance_serial).front()._position.x - kChildStep) < 1e-6f,
                "Preview motion and paused restore apply to the whole composition without moving child birth anchors again");
        Require(fixture._system->RestartPreview(fixture._scene->GetRegister(), fixture._entity, fixture._error) &&
                        fixture.Status()._children.empty() && fixture.Status()._composition_tick == 0u,
                "Preview restart clears all descendants/queues and rewinds only its private clock");
    }

    void CheckResidencyOwnership(ResourceMgr &resources)
    {
        const Guid child = Store(resources, "ResidencyChild", Description(1.0f, 1.0f));
        const Guid other_child = Store(resources, "ResidencyOtherChild", Description(1.0f, 1.0f));
        auto parent = Description(10.0f, 1.0f, false);
        parent._events = {Event(EVfxEventTrigger::kGameplay, child), Event(EVfxEventTrigger::kEffectComplete, other_child)};
        const Guid guid = Store(resources, "ResidencyParent", parent);
        const Vector<Guid> guids{guid, child, other_child};
        Vector<AssetHandle<VfxAsset>> handles;
        Vector<Ref<const VfxAsset>> snapshots;
        Vector<u64> revisions;
        for (const auto &asset_guid: guids)
        {
            const auto handle = resources.GetAssetHandle<VfxAsset>(asset_guid);
            Require(handle.Resolve() && !resources.Authoring().EditState(asset_guid).IsDirty(),
                    "residency fixture assets are Ready and clean; dirty state cannot hide missing consumer demand");
            Require(resources.GetAssetRegistry().QueryResidency(handle)._counts[static_cast<size_t>(EAssetPinReason::kConsumer)] == 0u,
                    "fresh fixture handles and exact Refs create no implicit consumer pin");
            handles.push_back(handle);
            snapshots.push_back(handle.Resolve());
            revisions.push_back(handle.GetRevision());
        }
        const auto verify = [&](u64 consumers)
        {
            for (size_t index = 0u; index < handles.size(); ++index)
            {
                const auto residency = resources.GetAssetRegistry().QueryResidency(handles[index]);
                Require(residency._counts[static_cast<size_t>(EAssetPinReason::kConsumer)] == consumers,
                        "each live composition owns one consumer pin for its root and every unique child asset");
                Require(handles[index].GetRevision() == revisions[index] && handles[index].Resolve() == snapshots[index],
                        "forced trim cannot change root/child revisions or current payloads while their composition owns demand");
            }
        };
        Fixture scene(guid), preview(guid);
        VfxSimulationConfig config;
        config._max_steps_per_advance = 1u;
        Require(preview._system->BindPreview(preview._scene->GetRegister(), preview._entity, handles[0].Resolve(),
                    resources.Authoring().EditState(guid)._revision, handles[0].GetRevision(), config, false, 0u, preview._error),
                "independent Preview binds its own residency demand for the exact same closure");
        Vector<ECS::VfxPinnedAssetSnapshot> retained_scene, retained_preview;
        Require(scene._system->CopyPinnedAssets(scene._entity, retained_scene, scene._error) && retained_scene.size() == 3u &&
                        preview._system->CopyPinnedAssets(preview._entity, retained_preview, preview._error) && retained_preview.size() == 3u,
                "public pinned-asset DTOs expose exact root and complete child versions without owning demand themselves");
        verify(2u);
        resources.EvictUnused();
        verify(2u);
        Require(scene.Control(ECS::EVfxPlaybackAction::kRestart) &&
                        preview._system->RestartPreview(preview._scene->GetRegister(), preview._entity, preview._error),
                "Scene repin and Preview session restart retain continuous residency ownership");
        verify(2u);
        Require(scene.Trigger(parent._events.front()._id), "pinned child may be instantiated after pressure without reloading its version");
        scene.Step();
        Require(scene.Status()._children.size() == 1u, "residency protection precedes child instantiation and covers unused closure edges too");
        resources.EvictUnused();
        verify(2u);
        scene._system->Reset();
        verify(1u);
        resources.EvictUnused();
        verify(1u);
        preview._scene->RemoveObject(preview._entity);
        preview.Step(0.0f);
        verify(0u);
        resources.EvictUnused();
        for (size_t index = 0u; index < handles.size(); ++index)
        {
            Require(!handles[index].Resolve() && handles[index].GetRevision() > revisions[index] && snapshots[index],
                    "after all owners release pins, forced trim evicts current despite retained exact snapshot Refs and DTOs");
            Require(resources.GetAssetRegistry().QueryResidency(handles[index])._counts[static_cast<size_t>(EAssetPinReason::kConsumer)] == 0u,
                    "Reset and pending removal release every root/closure consumer pin");
        }
        Require(retained_scene.front()._asset_snapshot == snapshots.front() && retained_preview.front()._asset_snapshot == snapshots.front(),
                "retired public snapshot DTOs retain immutable values without accidentally retaining consumer pins");
    }

    void CheckFailedRebuildResidency(ResourceMgr &resources)
    {
        for (u32 trail_failure = 0u; trail_failure < 2u; ++trail_failure)
        {
            const String suffix = trail_failure ? "Trail" : "Particle";
            const Guid old_child = Store(resources, (String("RebuildOldChild") + suffix).c_str(), Description(1.0f, 1.0f));
            const Guid new_child = Store(resources, (String("RebuildNewChild") + suffix).c_str(), Description(1.0f, 1.0f));
            auto previous = Description(10.0f, 1.0f, false);
            previous._events = {Event(EVfxEventTrigger::kGameplay, old_child)};
            const Guid old_root = Store(resources, (String("RebuildOldRoot") + suffix).c_str(), previous);
            auto replacement = Description(10.0f, 1.0f, false);
            replacement._events = {Event(EVfxEventTrigger::kGameplay, new_child)};
            replacement._emitters.front()._capacity = trail_failure ? 8u : 16u;
            if (trail_failure)
            {
                auto &renderer = replacement._emitters.front()._renderers.front();
                renderer._type = EVfxRendererType::kTrail;
                renderer._sort = EVfxSortMode::kNone;
                renderer._trail._max_points = 8u;
            }
            const Guid new_root = Store(resources, (String("RebuildNewRoot") + suffix).c_str(), replacement);
            const Vector<Guid> guids{old_root, old_child, new_root, new_child};
            const auto consumers = [&](const Guid &guid)
            {
                const auto residency = resources.GetAssetRegistry().QueryResidency(resources.GetAssetHandle<VfxAsset>(guid));
                return residency._counts[static_cast<size_t>(EAssetPinReason::kConsumer)];
            };
            Fixture fixture(old_root);
            Require(fixture.Trigger(previous._events.front()._id), "old composition queues a child before asset replacement");
            fixture.Step();
            Require(fixture.Status()._children.size() == 1u && consumers(old_root) == 1u && consumers(old_child) == 1u &&
                            consumers(new_root) == 0u && consumers(new_child) == 0u,
                    "old owner alone holds root and closure consumer pins before destructive rebuilding");
            const u64 residency_epoch = resources.GetAssetRegistry().ResidencyEpoch();
            Require(fixture.Control(ECS::EVfxPlaybackAction::kRestart) &&
                            resources.GetAssetRegistry().ResidencyEpoch() == residency_epoch &&
                            consumers(old_root) == 1u && consumers(old_child) == 1u,
                    "unchanged-root Scene Restart replaces closure pins without any zero-demand epoch transition");
            Require(fixture.Trigger(previous._events.front()._id), "restarted old owner can restore its live child before the failure regression");
            fixture.Step();
            Vector<ECS::VfxPinnedAssetSnapshot> retired;
            Require(fixture._system->CopyPinnedAssets(fixture._entity, retired, fixture._error), "retain old exact DTOs across failed rebuilding");
            fixture._system->SetReservedParticleBudget(8u);
            fixture._system->SetReservedTrailPointBudget(0u);
            fixture._scene->GetRegister().GetComponent<ECS::VfxComponent>(fixture._entity)->_asset_guid = new_root;
            fixture.Step(0.0f);
            const auto failed = fixture.Status();
            Require(!failed._available && failed._asset_guid == new_root && failed._error_code == "vfx_budget_exceeded" &&
                            failed._error_message.find(trail_failure ? "reserved-trail-point" : "reserved-particle") != String::npos &&
                            fixture._system->ReservedParticleCount() == 0u && fixture._system->ReservedTrailPointCount() == 0u &&
                            fixture._system->RenderSnapshots()->empty(),
                    "replacement fails at the intended reservation gate after retiring the old instance and output");
            for (const auto &guid: guids)
                Require(consumers(guid) == 0u, "failed destructive rebuild releases old root/closure pins and leaves no replacement staged pin");
            fixture._scene->RemoveObject(fixture._entity);
            fixture.Step(0.0f);
            for (const auto &guid: guids)
                Require(consumers(guid) == 0u, "pending removal after a failed rebuild neither retains nor recreates a consumer pin");
            resources.EvictUnused();
            for (const auto &guid: guids)
                Require(!resources.GetAssetHandle<VfxAsset>(guid).Resolve(), "all clean old/replacement payloads are reclaimable after failed-owner removal");
            Require(!retired.empty() && retired.front()._asset_snapshot,
                    "retained old DTO values remain readable without keeping a failed runtime owner resident");
        }
    }

    void Run(ResourceMgr &resources, const fs::path &root)
    {
        CheckNaturalEvents(resources);
        CheckEmptyAwakeCompletion(resources);
        CheckNestedLifetime(resources);
        CheckGameplayAndControls(resources);
        CheckBudgetsAndRemoval(resources);
        CheckRevisionAndSeed(resources);
        CheckTrailAndClockBudgets(resources);
        CheckInheritedPreviewFilter(resources);
        CheckPinnedPreview(resources);
        CheckResidencyOwnership(resources);
        CheckFailedRebuildResidency(resources);
        std::ofstream report(root / "VfxChildSceneSmoke-report.json", std::ios::binary);
        report << "{\"status\":\"PASS\",\"cpu_only\":true,\"five_event_kinds\":true,\"next_step_multi_frame_parity\":true,"
                  "\"nested_owner_release\":true,\"pause_stop_clear_restart\":true,\"bounded_events_instances_reservations\":true,"
                  "\"immutable_snapshots\":true,\"preview_motion_pinned_replay\":true,\"residency_consumer_pins_forced_trim\":true}";
        Require(report.good(), "child Scene report persists under the dedicated fresh fixture root");
    }
}
