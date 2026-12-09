    VfxEventDesc ChildBinding(EVfxEventTrigger trigger, Guid emitter_id = Guid::EmptyGuid())
    {
        VfxEventDesc binding;
        binding._trigger = trigger;
        binding._source_emitter_id = emitter_id;
        binding._child_asset_guid = Guid::Generate();
        return binding;
    }

    Ref<VfxEffectDesc> ChildEventEffect()
    {
        auto description = MakeRef<VfxEffectDesc>();
        auto &emitter = description->_emitters.front();
        emitter = MakeEmitter();
        emitter._capacity = 16u;
        emitter._duration = 0.125f;
        emitter._loop = false;
        emitter._emission._rate = 0.0f;
        emitter._emission._bursts = {{0.0f, 1u}};
        emitter._initialize._lifetime = {0.125f, 0.125f};
        description->_events = {ChildBinding(EVfxEventTrigger::kParticleBirth, emitter._id),
                                ChildBinding(EVfxEventTrigger::kParticleDeath, emitter._id),
                                ChildBinding(EVfxEventTrigger::kEmitterComplete, emitter._id),
                                ChildBinding(EVfxEventTrigger::kEffectComplete)};
        return description;
    }

    void TestChildEventBoundaries()
    {
        auto description = ChildEventEffect();
        VfxSimulationConfig config;
        config._fixed_step = 0.125f;
        VfxInstance instance(description, config);
        const auto transform = TrailTransform(3.0f, 4.0f, 5.0f);
        Vector<VfxSimulationEvent> events;
        Check(instance.IsValid() && instance.Play() && instance.Advance(0.0f, transform), "child event fixture initializes");
        instance.DrainEvents(events);
        Check(events.size() == 1u && events[0]._trigger == EVfxEventTrigger::kParticleBirth && events[0]._serial == 0u &&
                      events[0]._particle_serial == 0u && events[0]._time == 0.0 && events[0]._position.x == 3.0f &&
                      events[0]._position.y == 4.0f && events[0]._position.z == 5.0f, "birth event has exact zero boundary and world position");
        Check(instance.Advance(0.0f, transform), "repeated zero advance succeeds");
        instance.DrainEvents(events);
        Check(events.empty(), "zero boundary is committed once");
        Check(instance.Advance(0.125f, transform), "natural death step advances");
        instance.DrainEvents(events);
        Check(events.size() == 3u && events[0]._trigger == EVfxEventTrigger::kParticleDeath &&
                      events[1]._trigger == EVfxEventTrigger::kEmitterComplete && events[2]._trigger == EVfxEventTrigger::kEffectComplete &&
                      events[0]._particle_serial == 0u && events[0]._time == 0.125 && events[1]._time == 0.125 &&
                      events[2]._time == 0.125 && events[0]._serial == 1u && events[2]._serial == 3u,
              "death precedes node completion at the exact terminal step");
        Check(instance.Advance(0.0f, transform) && instance.Advance(0.125f, transform), "finished effect tolerates reads");
        instance.DrainEvents(events);
        Check(events.empty() && instance.Diagnostics()._events_generated == 4u, "completion emits once per playback");

        description = ChildEventEffect();
        description->_emitters.front()._emission._bursts = {{0.0625f, 1u}};
        description->_emitters.front()._initialize._lifetime = {1.0f, 1.0f};
        description->_emitters.front()._initialize._speed = {2.0f, 2.0f};
        Matrix4x4f rotated = Matrix4x4f::Identity();
        rotated[0][0] = 0.0f;
        rotated[0][1] = 1.0f;
        rotated[1][0] = -1.0f;
        rotated[1][1] = 0.0f;
        rotated[3][0] = 10.0f;
        VfxInstance delayed(description, config);
        Check(delayed.Play() && delayed.Advance(0.125f, rotated), "delayed transformed birth advances");
        delayed.DrainEvents(events);
        Vector<VfxParticleSample> samples;
        delayed.CopySamples(samples, true);
        Check(!events.empty() && events[0]._time == 0.0625 && events[0]._position.x == 10.0f && events[0]._position.y == 0.0f &&
                      samples.size() == 1u && Near(Length(samples[0]._position - events[0]._position), 0.125f, 1e-6f),
              "birth event position precedes remainder integration and is transformed once");
    }

    void TestChildEventBudgetAndControls()
    {
        auto description = ChildEventEffect();
        auto &emitter = description->_emitters.front();
        emitter._duration = 2.0f;
        emitter._initialize._lifetime = {2.0f, 2.0f};
        emitter._emission._bursts = {{0.0f, 4u}};
        emitter._emission._rate = 32.0f;
        description->_events.resize(1u);
        VfxSimulationConfig config;
        config._fixed_step = 0.125f;
        config._max_events_per_step = 2u;
        config._max_pending_events = 3u;
        VfxInstance instance(description, config);
        Check(instance.Play() && instance.Advance(0.0f), "bounded collector starts");
        Check(instance.Diagnostics()._event_requests == 4u && instance.Diagnostics()._events_generated == 2u &&
                      instance.Diagnostics()._dropped_events == 2u &&
                      instance.Diagnostics()._last_event_error_code == "event_step_budget_exceeded", "step cap reports rejected requests");
        Check(instance.Advance(0.125f), "pending cap step advances");
        Check(instance.Diagnostics()._event_requests == 8u && instance.Diagnostics()._events_generated == 3u &&
                      instance.Diagnostics()._dropped_events == 5u &&
                      instance.Diagnostics()._last_event_error_code == "event_queue_budget_exceeded", "pending cap is independent of step cap");
        Vector<VfxSimulationEvent> events;
        Check(instance.Pause() && instance.Advance(0.125f), "paused collector freezes without dropping pending");
        instance.DrainEvents(events);
        Check(events.size() == 3u && events[0]._serial == 0u && events[1]._serial == 1u && events[2]._serial == 4u &&
                      events[2]._particle_serial == 4u, "drops retain deterministic source serial gaps");
        Check(instance.Resume() && instance.Advance(0.125f), "resume produces pending births");
        instance.StopEmitting();
        instance.DrainEvents(events);
        Check(events.empty(), "StopEmit cancels undelivered automatic events");
        Check(instance.Advance(0.25f), "StopEmit drains without new automatic events");
        instance.DrainEvents(events);
        Check(events.empty(), "explicit stop suppresses completion and death dispatch");
        Check(instance.Restart() && instance.Advance(0.0f), "restart resets event epoch");
        instance.DrainEvents(events);
        Check(events.size() == 2u && events[0]._serial == 0u && events[0]._particle_serial == 0u &&
                      instance.Diagnostics()._event_requests == 4u, "restart resets event serials and counters");
        VfxInstance stopped(ChildEventEffect(), config);
        Check(stopped.Play() && stopped.Advance(0.0f), "full automatic-event stop fixture starts");
        stopped.DrainEvents(events);
        Check(events.size() == 1u, "full stop fixture drains its initial birth event");
        stopped.StopEmitting();
        Check(stopped.Advance(0.125f) && stopped.Diagnostics()._died == 1u && stopped.State() == EVfxInstanceState::kFinished,
              "explicit stop advances through an actual natural particle death and node completion");
        stopped.DrainEvents(events);
        Check(events.empty(), "explicit stop suppresses subscribed death/emitter/effect completion records");
        description = ChildEventEffect();
        description->_events.clear();
        VfxInstance no_consumer(description, config);
        Check(no_consumer.Play() && no_consumer.Advance(0.125f), "legacy emitter has no event consumers");
        no_consumer.DrainEvents(events);
        Check(events.empty() && no_consumer.Diagnostics()._event_requests == 0u && no_consumer.Diagnostics()._events_generated == 0u,
              "unsubscribed particle stages produce no records");
    }

    void TestChildEventPrewarmAndTrail()
    {
        VfxSimulationConfig config;
        config._fixed_step = 0.125f;
        Vector<VfxSimulationEvent> events;
        VfxInstance zero(ChildEventEffect(), config);
        Check(zero.Prewarm(0.0f, TrailTransform(7.0f)) && zero.Advance(0.0f), "zero prewarm shares initial playback boundary");
        zero.DrainEvents(events);
        Check(events.size() == 1u && events[0]._trigger == EVfxEventTrigger::kParticleBirth && events[0]._position.x == 7.0f,
              "Prewarm zero emits the initial birth once");
        VfxInstance warm(ChildEventEffect(), config);
        Check(warm.Prewarm(0.125f), "positive prewarm shares the initial boundary and one fixed step");
        warm.DrainEvents(events);
        Check(warm.Diagnostics()._tick == 1u && warm.SimulationTime() == 0.125 && warm.Diagnostics()._spawned == 1u &&
                      warm.Diagnostics()._died == 1u && events.size() == 4u && events.front()._time == 0.0 && events.back()._time == 0.125,
              "positive prewarm emits one birth then finite death and completion, without duplicate zero bursts");
        auto disabled = ChildEventEffect();
        disabled->_emitters.front()._enabled = false;
        disabled->_events = {ChildBinding(EVfxEventTrigger::kEffectComplete)};
        VfxInstance empty(disabled, config);
        Check(empty.Prewarm(0.0f) && empty.Advance(0.0f), "disabled-root prewarm commits completion boundary");
        empty.DrainEvents(events);
        Check(events.size() == 1u && events[0]._trigger == EVfxEventTrigger::kEffectComplete && events[0]._time == 0.0,
              "disabled root completion survives Prewarm and emits once");
        Check(empty.Advance(0.125f), "finished disabled effect remains readable");
        empty.DrainEvents(events);
        Check(events.empty(), "disabled effect completion does not repeat");
        auto trail = ChildEventEffect();
        auto &emitter = trail->_emitters.front();
        emitter = TrailEmitter();
        emitter._loop = false;
        emitter._duration = 0.125f;
        emitter._emission._rate = 0.0f;
        emitter._emission._bursts.clear();
        emitter._renderers.front()._trail._point_lifetime = 0.5f;
        trail->_events = {ChildBinding(EVfxEventTrigger::kEmitterComplete, emitter._id), ChildBinding(EVfxEventTrigger::kEffectComplete)};
        VfxInstance draining(trail, config);
        Check(draining.Play() && draining.Advance(0.0f) && draining.Advance(0.125f, TrailTransform(0.5f)), "trail completes emission");
        draining.DrainEvents(events);
        Check(events.empty() && draining.Diagnostics()._trail_points > 0u, "live Trail reserve delays natural completion");
        for (u32 step = 0u; step < 3u; ++step)
        {
            Check(draining.Advance(0.125f), "trail points drain at fixed time");
            draining.DrainEvents(events);
            Check(events.empty(), "completion is not early while final Trail point remains");
        }
        Check(draining.Advance(0.125f), "last Trail point expires");
        draining.DrainEvents(events);
        Check(events.size() == 2u && events[0]._trigger == EVfxEventTrigger::kEmitterComplete &&
                      events[1]._trigger == EVfxEventTrigger::kEffectComplete && draining.Diagnostics()._trail_points == 0u,
              "node completion waits for finite Trail drain");
    }
