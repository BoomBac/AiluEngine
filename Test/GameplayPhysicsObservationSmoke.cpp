#include "Framework/Common/Application.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Render/Camera.h"
#include "Framework/Common/Log.h"
#include "Gameplay/GameplayRunSession.h"
#include "Input/InputSystem.h"
#include "Physics/2D/Physics2DSystem.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Render/RenderPipeline.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Scene.h"
#include <algorithm>
#include <cmath>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::ECS;
    using namespace Ailu::SceneManagement;
    namespace fs = std::filesystem;
    u32 s_checks = 0u;
    u32 s_cases = 0u;
    void Check(bool condition, const String &message)
    {
        std::ofstream("checks.txt", std::ios::app) << (condition ? "PASS " : "FAIL ") << message << '\n';
        if (!condition)
        {
            throw std::runtime_error(message);
        }
        ++s_checks;
    }
    void Require(const Physics3DResult &result, const String &message)
    {
        Check(static_cast<bool>(result), message + ": " + result._message);
    }
    bool Near(f32 a, f32 b) { return std::abs(a - b) < 0.00001f; }
    bool Same(const Vector2f &a, const Vector2f &b) { return Near(a.x, b.x) && Near(a.y, b.y); }
    bool Same(const Vector3f &a, const Vector3f &b) { return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z); }
    void FinishCase(const char *name)
    {
        ++s_cases;
        std::cout << "CASE PASS " << name << std::endl;
    }
    class ObservationPipeline final : public Render::RenderPipeline {};
    class PrePhysicsOnce final : public System
    {
        DECLARE_SYSTEM(PrePhysicsOnce)
    public:
        std::function<void()> _callback;
        void Update(Register &, f32) override
        {
            auto callback = std::move(_callback);
            if (callback)
            {
                callback();
            }
        }
        ESystemPhase GetPhase() const override { return ESystemPhase::kPrePhysics; }
        Ref<System> Clone() override { return MakeRef<PrePhysicsOnce>(); }
    };
    void AddBoxComponents(Scene &scene, Entity entity, bool dynamic, bool trigger = false)
    {
        auto &registry = scene.GetRegister();
        registry.AddComponent<CCollider>(entity)._is_trigger = trigger;
        if (dynamic)
        {
            auto &rigid = registry.AddComponent<CRigidBody>(entity);
            rigid._mass = 2.0f;
            rigid._gravity_scale = 0.0f;
        }
    }
    Entity Box(Scene &scene, const Vector3f &position, bool dynamic, bool trigger = false)
    {
        const auto entity = scene.AddObject("SessionBox", Guid::Generate(), false);
        scene.GetRegister().GetComponent<TransformComponent>(entity)->SetLocalPosition(position);
        AddBoxComponents(scene, entity, dynamic, trigger);
        return entity;
    }
    struct SensorPair { Guid _sensor; Guid _visitor; };
    SensorPair Add2DPair(Scene &scene)
    {
        auto &registry = scene.GetRegister();
        Signature signature;
        signature.set(registry.GetComponentTypeID<TransformComponent>());
        signature.set(registry.GetComponentTypeID<Collider2DComponent>());
        registry.RegisterSystem<Physics2DSystem>(signature);
        SensorPair pair{Guid::Generate(), Guid::Generate()};
        const auto sensor = scene.AddObject("Sensor", pair._sensor, false);
        ColliderShape2D shape;
        shape._is_trigger = true;
        registry.AddComponent<Collider2DComponent>(sensor)._shapes.push_back(shape);
        const auto visitor = scene.AddObject("Visitor", pair._visitor, false);
        registry.AddComponent<RigidBody2DComponent>(visitor)._gravity_scale = 0.0f;
        registry.AddComponent<Collider2DComponent>(visitor)._shapes.emplace_back();
        return pair;
    }
    struct RunCase
    {
        Ref<Scene> _source = MakeRef<Scene>("GameplayPhysicsObservation", false);
        GameplayRunSession _session;
        RunCase() { _source->SetAssetGuid(Guid::Generate()); }
        ~RunCase()
        {
            String ignored;
            if (_session.HasActiveRun())
            {
                _session.Stop(true, ignored);
            }
            SceneMgr::Get().CloseTemporaryScene();
            // No frame was submitted; still join before releasing the normal retired Scene owners.
            Application::Get().WaitForPendingRenderFrame();
            SceneMgr::Get().ReleaseRetiredRuntimeScene();
        }
        void Start(bool observe)
        {
            SceneMgr::Get().OpenTemporaryScene(_source);
            GameplayRunConfig config;
            config._run_id = "physics-session-" + std::to_string(s_cases);
            config._scene_guid = _source->AssetGuid().ToString();
            config._observe_physics_events = observe;
            config._steps_per_tick = 1u;
            config._max_steps = 512u;
            String error;
            Check(_session.Start(config, error), "real Session Start: " + error);
            Check(_session.RuntimeScene() != _source.get() && _session.RuntimeScene() == SceneMgr::Get().ActiveScene(),
                  "Session binds the actual Play clone");
        }
        Scene &Runtime()
        {
            auto *scene = SceneMgr::Get().ActiveScene();
            Check(scene != nullptr && scene == _session.RuntimeScene(), "fixture borrows the verified runtime Scene");
            return *scene;
        }
        void Step()
        {
            const u64 before = _session.CurrentStep();
            String error;
            if (!_session.RequestSteps(1u, error))
            {
                throw std::runtime_error("RequestSteps: " + error);
            }
            _session.Tick();
            if (!_session.HasActiveRun() || _session.CurrentStep() != before + 1u)
            {
                throw std::runtime_error("Session step failed: " + _session.Status()._error_message);
            }
        }
        void Stop(bool cancel)
        {
            String error;
            Check(_session.Stop(cancel, error), "Session Stop: " + error);
        }
    };
    const GameplayEvent *FindPhysics(const GameplayRunSession &session, u32 dimension, const String &phase, const String &guid = {})
    {
        for (const auto &event : session.Events())
        {
            if (event._physics_event && event._physics_event->_dimension == dimension && event._physics_event->_phase == phase &&
                (guid.empty() || event._entity_guid == guid || event._other_entity_guid == guid))
            {
                return &event;
            }
        }
        return nullptr;
    }
    size_t PhysicsCount(const GameplayRunSession &session, u32 dimension)
    {
        return std::count_if(session.Events().begin(), session.Events().end(), [dimension](const auto &event)
            { return event._physics_event && event._physics_event->_dimension == dimension; });
    }
    void Default2DAndLifetime()
    {
        RunCase fixture;
        const auto pair = Add2DPair(*fixture._source);
        Box(*fixture._source, Vector3f(0), false, true);
        Box(*fixture._source, Vector3f(0, 0, 0.8f), true);
        const bool input_before = Application::Get().IsAutomaticInputUpdateEnabled();
        const bool scene_before = Application::Get().IsAutomaticSceneUpdateEnabled();
        const bool polling_before = Application::Get().GetInputSystem().IsDevicePollingEnabled();
        fixture.Start(false);
        auto &scene = fixture.Runtime();
        auto &world = scene.GetRegister().GetSystem<Physics2DSystem>()->World();
        PhysicsContact2D native;
        u32 observed = 0u;
        auto events = world._OnContact;
        const auto token = events.Subscribe([&](const PhysicsContact2D &contact) { native = contact; ++observed; });
        const auto lifetime = fixture._session.RunLifetime();
        const String first_instance = fixture._session.Status()._run_instance;
        const String caller_id = fixture._session.Status()._run_id;
        auto &physics_3d = *scene.GetRegister().GetSystem<Physics3DSystem>();
        u32 native_3d_count = 0u;
        u64 native_3d_token = 0u;
        Require(physics_3d.ObserveContacts([&](const Physics3DEntityContact &) { ++native_3d_count; }, native_3d_token),
                "independent native 3D oracle for default run");
        Check(!first_instance.empty() && !lifetime.expired() && !fixture._session.IsPhysicsObservationEnabled(),
              "legacy run has a lifetime without opt-in physics trace");
        fixture.Step();
        Check(observed == 1u && native._type == EPhysicsContact2DType::kTriggerBegin, "actual legacy 2D sensor produces one native event");
        const auto &queue = fixture._session.Events();
        Check(queue.size() == 2u && queue.front()._type == "run_start" && native_3d_count > 0u,
              "default queue retains only run_start/legacy 2D despite actual simultaneous 3D contact");
        const auto &event = queue.back();
        Check(event._type == "trigger_begin" && !event._physics_event && event._domain == "gameplay" && event._step == 1u,
              "default 2D event keeps its old type and has no typed physics extension");
        Check(event._entity_guid == scene.GetEntityGuid(native._entity_a).ToString() &&
              event._other_entity_guid == scene.GetEntityGuid(native._entity_b).ToString() && Same(event._normal, native._normal) &&
              Same(event._position, Vector3f(native._point.x, native._point.y, 0.0f)) &&
              event._payload == "object_types=" + std::to_string(static_cast<u32>(native._object_type_a)) + "," +
                  std::to_string(static_cast<u32>(native._object_type_b)), "legacy GUIDs, normal2, position and payload match real native values");
        GameplayRunSnapshot first, repeated;
        String error;
        const Vector<String> selected{pair._sensor.ToString(), pair._visitor.ToString()};
        Check(fixture._session.Snapshot(first, 128u, selected, 128u, error) &&
              fixture._session.Snapshot(repeated, 128u, selected, 128u, error) && first._state_hash == repeated._state_hash,
              "unchanged repeated snapshot preserves state_hash");
        Check(!fixture._session.ReadPhysicsTraceStatus(2u)._complete && !fixture._session.ReadPhysicsTraceStatus(3u)._complete,
              "default run cannot claim opt-in trace completeness");
        events.Unsubscribe(token);
        physics_3d.Unsubscribe(native_3d_token);
        fixture.Stop(false);
        Check(lifetime.expired() && fixture._session.RuntimeScene() == nullptr && !SceneMgr::Get().IsPlaying(),
              "normal Stop expires callbacks and releases its Play scene");
        Check(Application::Get().IsAutomaticInputUpdateEnabled() == input_before &&
              Application::Get().IsAutomaticSceneUpdateEnabled() == scene_before &&
              Application::Get().GetInputSystem().IsDevicePollingEnabled() == polling_before, "Stop restores Application/input flags");
        fixture.Start(false);
        Check(lifetime.expired() && !fixture._session.RunLifetime().expired(), "new run never revives an earlier callback lifetime");
        Check(fixture._session.Status()._run_id == caller_id && fixture._session.Status()._run_instance != first_instance &&
              !fixture._session.Status()._run_instance.empty(), "repeated caller run_id still gets a distinct opaque run_instance");
        fixture.Step();
        Check(fixture._session.Events().size() == 2u, "restart has one 2D subscription and no prior-run callback");
        const auto cancelled = fixture._session.RunLifetime();
        fixture.Stop(true);
        Check(cancelled.expired() && fixture._session.Status()._state == EGameplayRunState::kCancelled, "cancel expires the new run lifetime");
        FinishCase("default_2d_and_run_lifetime");
    }
    void FirstPrePhysicsAndGeneration()
    {
        RunCase fixture;
        Box(*fixture._source, Vector3f(0), false);
        fixture.Start(true);
        auto &scene = fixture.Runtime();
        auto &registry = scene.GetRegister();
        auto &physics = *registry.GetSystem<Physics3DSystem>();
        Check(physics.GetWorldEpoch() == 0u && !fixture._session.ReadPhysicsTraceStatus(3u)._complete &&
              fixture._session.ReadPhysicsTraceStatus(3u)._reason == "not_ready", "Start never synchronizes a not-ready native 3D world");
        Entity moving = kInvalidEntity;
        Guid moving_guid;
        bool pre_in_progress = false;
        Check(!fixture._session.IsStepInProgress(), "Session is outside a step after Start");
        auto *pre = registry.RegisterSystem<PrePhysicsOnce>(Signature{});
        pre->_callback = [&]
        {
            pre_in_progress = fixture._session.IsStepInProgress();
            moving = Box(scene, Vector3f(0, 0, 0.8f), true);
            moving_guid = scene.GetEntityGuid(moving);
        };
        Physics3DEntityContact native_first;
        u32 native_begins = 0u;
        bool middle_not_ready = true, old_end_seen = false;
        u64 observer = 0u;
        Require(physics.ObserveContacts([&](const Physics3DEntityContact &contact)
        {
            const auto trace = fixture._session.ReadPhysicsTraceStatus(3u);
            middle_not_ready = middle_not_ready && !trace._complete && trace._reason == "not_ready";
            if (contact._type == EPhysics3DContactType::kBegin)
            {
                native_first = contact;
                ++native_begins;
            }
            if (contact._type == EPhysics3DContactType::kEnd)
            {
                old_end_seen = old_end_seen || contact._self == moving || contact._other == moving;
            }
        }, observer), "independent native contact oracle");
        fixture.Step();
        Check(pre_in_progress && !fixture._session.IsStepInProgress(), "actual PrePhysics is inside Step and Tick returns outside it");
        Check(moving != kInvalidEntity && physics.HasBody(moving) && physics.GetStepCount() == 1u && native_begins == 1u,
              "actual first PrePhysics creation emits its first native contact in the same step");
        const auto *begin = FindPhysics(fixture._session, 3u, "begin", moving_guid.ToString());
        Check(begin != nullptr && PhysicsCount(fixture._session, 3u) == 1u && middle_not_ready,
              "Session observes first contact once and never claims complete inside dispatch");
        Check(native_first._self < native_first._other && begin->_entity_guid == scene.GetEntityGuid(native_first._self).ToString() &&
              begin->_other_entity_guid == scene.GetEntityGuid(native_first._other).ToString() &&
              begin->_physics_event->_entity == native_first._self && begin->_physics_event->_other_entity == native_first._other &&
              Same(begin->_physics_event->_normal3, native_first._normal) && std::abs(begin->_physics_event->_normal3.z) > 0.9f &&
              DotProduct(begin->_physics_event->_normal3, registry.GetComponent<TransformComponent>(native_first._other)->GetLocalPosition() -
                  registry.GetComponent<TransformComponent>(native_first._self)->GetLocalPosition()) > 0.0f,
              "typed data preserves canonical full identities, pair orientation and actual Z normal");
        const u64 epoch = physics.GetWorldEpoch();
        Check(begin->_physics_event->_world_epoch == epoch && begin->_step == 1u && begin->_domain == "physics" &&
              Same(begin->_normal, Vector2f::kZero) && begin->_payload.empty() && fixture._session.ReadPhysicsTraceStatus(3u)._complete,
              "current typed epoch keeps legacy normal2 and payload unchanged");
        const String old_guid = moving_guid.ToString();
        registry.Destroy(moving); // Actual ECS destruction; native reconciliation/End occurs on the next Session step.
        Entity replacement = kInvalidEntity;
        for (u32 attempt = 0u; attempt < 1024u; ++attempt)
        {
            const auto entity = scene.AddObject("GenerationCandidate", Guid::Generate(), false);
            if (EntityIndex(entity) == EntityIndex(moving))
            {
                replacement = entity;
                break;
            }
        }
        Check(replacement != kInvalidEntity && replacement != moving && EntityGeneration(replacement) != EntityGeneration(moving),
              "fixture reuses the deleted native index with a different full generation before End dispatch");
        const String new_guid = scene.GetEntityGuid(replacement).ToString();
        Check(new_guid != old_guid, "replacement uses a distinct GUID");
        registry.GetComponent<TransformComponent>(replacement)->SetLocalPosition(Vector3f(0, 0, 0.8f));
        AddBoxComponents(scene, replacement, true);
        fixture.Step();
        const auto *ended = FindPhysics(fixture._session, 3u, "end", old_guid);
        const auto *new_begin = FindPhysics(fixture._session, 3u, "begin", new_guid);
        Check(!registry.IsAlive(moving) && old_end_seen && ended != nullptr, "native deletion End resolves cached dead full Entity after index reuse");
        Check(ended->_entity_guid != new_guid && ended->_other_entity_guid != new_guid && ended->_physics_event->_world_epoch == epoch &&
              (ended->_physics_event->_entity == moving || ended->_physics_event->_other_entity == moving) && new_begin != nullptr &&
              new_begin->_entity_guid != old_guid && new_begin->_other_entity_guid != old_guid &&
              (new_begin->_physics_event->_entity == replacement || new_begin->_physics_event->_other_entity == replacement),
              "dead End cannot redirect to replacement, whose new Begin carries only its own GUID/full Entity");
        Check(fixture._session.ReadPhysicsTraceStatus(3u)._complete && middle_not_ready, "valid distinct-GUID generation reuse preserves complete trace");
        std::cout << "METRIC old_entity=" << moving << " replacement=" << replacement << '\n';
        physics.Unsubscribe(observer);
        FinishCase("first_prephysics_canonical_deleted_end_full_generation");
    }
    void ReusedGuidIsIncomplete()
    {
        RunCase fixture;
        Box(*fixture._source, Vector3f(0), false, true);
        const Entity source_moving = Box(*fixture._source, Vector3f(0, 0, 0.8f), true);
        const Guid guid = fixture._source->GetEntityGuid(source_moving);
        fixture.Start(true);
        auto &scene = fixture.Runtime();
        auto &registry = scene.GetRegister();
        auto &physics = *registry.GetSystem<Physics3DSystem>();
        const Entity old_entity = scene.FindEntity(guid);
        fixture.Step();
        Check(FindPhysics(fixture._session, 3u, "begin", guid.ToString()) != nullptr, "GUID-reuse fixture observes original identity");
        scene.RemoveObject(old_entity);
        fixture.Step();
        Check(!registry.IsAlive(old_entity) && scene.FindEntity(guid) == kInvalidEntity &&
              FindPhysics(fixture._session, 3u, "end", guid.ToString()) != nullptr,
              "normal Scene deletion removes original GUID and retains its legitimate historical End");
        const size_t retained = PhysicsCount(fixture._session, 3u);
        const Entity replacement = scene.AddObject("SameGuidNewEntity", guid, false);
        Check(replacement != old_entity && scene.FindEntity(guid) == replacement, "same GUID now resolves to a different actual full Entity");
        registry.GetComponent<TransformComponent>(replacement)->SetLocalPosition(Vector3f(0, 0, 0.8f));
        AddBoxComponents(scene, replacement, true);
        bool new_native_begin = false;
        u64 observer = 0u;
        Require(physics.ObserveContacts([&](const Physics3DEntityContact &contact)
        {
            new_native_begin = new_native_begin || (contact._type == EPhysics3DContactType::kBegin &&
                (contact._self == replacement || contact._other == replacement));
        }, observer), "native same-GUID replacement oracle");
        fixture.Step();
        const auto status = fixture._session.ReadPhysicsTraceStatus(3u);
        Check(new_native_begin && !status._complete && status._reason == "identity_unavailable" &&
              PhysicsCount(fixture._session, 3u) == retained, "real new contact cannot borrow previous full Entity history by reusing its GUID");
        fixture._session.RecordEvent("after_rejected_identity", {}, {}, Vector3f::kZero);
        Check(fixture._session.Events().back()._sequence > fixture._session.Events()[fixture._session.Events().size() - 2u]._sequence + 1u,
              "rejected real identity attempt still advances the shared event sequence");
        physics.Unsubscribe(observer);
        FinishCase("same_guid_new_full_entity_rejected");
    }
    void TokenLossAndEpoch()
    {
        RunCase fixture;
        Box(*fixture._source, Vector3f(0), false, true);
        Box(*fixture._source, Vector3f(0, 0, 0.8f), true);
        fixture.Start(true);
        auto &scene = fixture.Runtime();
        auto &physics = *scene.GetRegister().GetSystem<Physics3DSystem>();
        fixture.Step();
        const u64 epoch = physics.GetWorldEpoch();
        const size_t count = PhysicsCount(fixture._session, 3u);
        Check(fixture._session.ReadPhysicsTraceStatus(3u)._complete && count > 0u, "token-loss fixture begins with actual complete native trace");
        physics.Stop(scene.GetRegister());
        physics.SetSimulating(true);
        const auto stopped = fixture._session.ReadPhysicsTraceStatus(3u);
        Check(physics.GetWorldEpoch() == epoch && !stopped._complete && stopped._reason == "observer_lost",
              "Stop/resume in the same epoch exposes invalidated native observer ownership");
        fixture.Step();
        Check(!fixture._session.ReadPhysicsTraceStatus(3u)._complete && PhysicsCount(fixture._session, 3u) == count,
              "resume cannot silently recreate an observer or claim empty complete trace");
        fixture.Stop(true);
        fixture.Start(true);
        auto &new_scene = fixture.Runtime();
        auto &new_physics = *new_scene.GetRegister().GetSystem<Physics3DSystem>();
        fixture.Step();
        const u64 new_epoch = new_physics.GetWorldEpoch();
        Check(fixture._session.ReadPhysicsTraceStatus(3u)._complete, "new explicit run has a fresh proven observer");
        new_physics.Clear(new_scene.GetRegister());
        new_physics.SetSimulating(true);
        Check(!fixture._session.ReadPhysicsTraceStatus(3u)._complete, "Clear immediately invalidates prior trace ownership");
        fixture.Step();
        Check(new_physics.GetWorldEpoch() != 0u && new_physics.GetWorldEpoch() != new_epoch &&
              !fixture._session.ReadPhysicsTraceStatus(3u)._complete, "native world rebuild cannot restore a prior run binding");
        FinishCase("native_token_loss_stop_and_epoch_rebuild");
    }
    void TruncatedQueue()
    {
        RunCase fixture;
        Box(*fixture._source, Vector3f(0), false, true);
        const auto source_moving = Box(*fixture._source, Vector3f(0, 0, 0.8f), true);
        const Guid guid = fixture._source->GetEntityGuid(source_moving);
        fixture.Start(true);
        auto &scene = fixture.Runtime();
        auto &physics = *scene.GetRegister().GetSystem<Physics3DSystem>();
        fixture.Step();
        const Entity moving = scene.FindEntity(guid);
        u32 attempts = 0u;
        while (fixture._session.Events().size() < 128u && attempts++ < 160u)
        {
            const auto result = physics.Wake(scene.GetRegister(), moving);
            if (!result)
            {
                throw std::runtime_error("Wake: " + result._message);
            }
            fixture.Step();
        }
        Check(fixture._session.Events().size() == 128u && !fixture._session.EventsTruncated(), "actual native Stay fills exactly one 128-event queue");
        const auto retained = fixture._session.Events();
        for (u32 index = 0u; index < 3u; ++index)
        {
            Require(physics.Wake(scene.GetRegister(), moving), "wake real visitor past Session event capacity");
            fixture.Step();
        }
        const auto &events = fixture._session.Events();
        Check(events.size() == 128u && fixture._session.EventsTruncated(), "extra actual contact attempts drop new events and flag truncation");
        bool same_prefix = true;
        for (size_t index = 0u; index < retained.size(); ++index)
        {
            same_prefix = same_prefix && events[index]._sequence == retained[index]._sequence && events[index]._type == retained[index]._type &&
                events[index]._step == retained[index]._step && events[index]._entity_guid == retained[index]._entity_guid &&
                events[index]._other_entity_guid == retained[index]._other_entity_guid && Same(events[index]._position, retained[index]._position);
        }
        Check(same_prefix && events.front()._type == "run_start" && events.back()._sequence == 128u,
              "earliest prefix and monotonic retained sequence stay unchanged under drop-new overflow");
        Check(!fixture._session.ReadPhysicsTraceStatus(3u)._complete && fixture._session.ReadPhysicsTraceStatus(3u)._reason == "truncated",
              "Session overflow is explicitly incomplete rather than a zero-count proof");
        GameplayRunSnapshot snapshot;
        String error;
        Check(fixture._session.Snapshot(snapshot, 128u, {}, 128u, error) && snapshot._events.size() == 128u && snapshot._events_truncated,
              "native snapshot projects retained events and truncation truthfully");
        FinishCase("actual_native_stay_earliest128_dropnew");
    }
    void LossAndEpoch2D()
    {
        RunCase fixture;
        const auto pair = Add2DPair(*fixture._source);
        fixture.Start(true);
        auto &scene = fixture.Runtime();
        auto &world = scene.GetRegister().GetSystem<Physics2DSystem>()->World();
        auto event_view = world._OnContact;
        u32 native_begins = 0u;
        const auto token = event_view.Subscribe([&](const PhysicsContact2D &contact)
        {
            if (contact._type == EPhysicsContact2DType::kTriggerBegin)
            {
                ++native_begins;
            }
        });
        fixture.Step();
        const u64 epoch = world.GetEpoch();
        const auto *begin = FindPhysics(fixture._session, 2u, "begin");
        Check(begin != nullptr && begin->_physics_event->_is_trigger && begin->_physics_event->_world_epoch == epoch &&
              Same(begin->_physics_event->_normal3, Vector3f(begin->_normal.x, begin->_normal.y, 0.0f)) &&
              begin->_payload.starts_with("object_types=") && scene.GetEntityGuid(begin->_physics_event->_entity).ToString() == begin->_entity_guid &&
              scene.GetEntityGuid(begin->_physics_event->_other_entity).ToString() == begin->_other_entity_guid,
              "opt-in 2D retains legacy normal/payload and records native full identities");
        Check(native_begins == 1u && world.GetEventLossCount() == 0u && fixture._session.ReadPhysicsTraceStatus(2u)._complete,
              "2D observation begins with an actual zero-loss epoch baseline");
        scene.RemoveObject(scene.FindEntity(pair._visitor));
        fixture.Step();
        Check(world.GetEpoch() == epoch && world.GetEventLossCount() > 0u &&
              !fixture._session.ReadPhysicsTraceStatus(2u)._complete && fixture._session.ReadPhysicsTraceStatus(2u)._reason == "native_event_loss",
              "actual deleted Box2D shape loses native End and invalidates the Session trace");
        const auto before = PhysicsCount(fixture._session, 2u);
        world.Shutdown();
        Check(world.GetEpoch() == 0u && !fixture._session.ReadPhysicsTraceStatus(2u)._complete, "2D Shutdown cannot leave a complete trace");
        world.Initialize();
        Check(world.GetEpoch() != epoch && world.GetEventLossCount() == 0u && !fixture._session.ReadPhysicsTraceStatus(2u)._complete,
              "new 2D epoch cannot reset the earlier trace into false success");
        const auto visitor = scene.AddObject("NewVisitor", Guid::Generate(), false);
        scene.GetRegister().AddComponent<RigidBody2DComponent>(visitor)._gravity_scale = 0.0f;
        scene.GetRegister().AddComponent<Collider2DComponent>(visitor)._shapes.emplace_back();
        fixture.Step();
        Check(native_begins == 2u && PhysicsCount(fixture._session, 2u) == before && !fixture._session.ReadPhysicsTraceStatus(2u)._complete,
              "same EventView survives World reinitialize while Session rejects its new epoch");
        event_view.Unsubscribe(token);
        FinishCase("actual_2d_loss_and_world_eventview_epoch");
    }
    void SceneChangeAndDestructor()
    {
        RunCase fixture;
        Box(*fixture._source, Vector3f(0), false, true);
        Box(*fixture._source, Vector3f(0, 0, 0.8f), true);
        fixture.Start(true);
        fixture.Step();
        const auto lifetime = fixture._session.RunLifetime();
        auto replacement = MakeRef<Scene>("SameGuidReplacement", false);
        replacement->SetAssetGuid(fixture._source->AssetGuid());
        SceneMgr::Get().OpenTemporaryScene(replacement);
        Check(fixture._session.RuntimeScene() == nullptr, "same-GUID Scene replacement fails the runtime instance guard");
        GameplayRunSnapshot snapshot;
        String error;
        Check(!fixture._session.Snapshot(snapshot, 128u, {}, 128u, error), "snapshot rejects lost owner before the next Tick");
        fixture._session.Tick();
        Check(lifetime.expired() && fixture._session.Status()._state == EGameplayRunState::kFailed &&
              fixture._session.Status()._error_code == "scene_identity_mismatch" && SceneMgr::Get().ActiveScene() == replacement.get(),
              "scene loss expires old callbacks without redirecting into the replacement");
        {
            GameplayRunSession failed;
            GameplayRunConfig config;
            config._scene_guid = Guid::Generate().ToString();
            Check(!failed.Start(config, error) && failed.RunLifetime().expired() && SceneMgr::Get().ActiveScene() == replacement.get(),
                  "rejected Start creates no callback owner and leaves Scene untouched");
        }
        std::weak_ptr<void> destroyed;
        {
            GameplayRunSession session;
            GameplayRunConfig config;
            config._scene_guid = replacement->AssetGuid().ToString();
            config._observe_physics_events = true;
            Check(session.Start(config, error), "actual short-lived observed Session starts");
            destroyed = session.RunLifetime();
        }
        Check(destroyed.expired() && !SceneMgr::Get().IsPlaying() && SceneMgr::Get().ActiveScene() == replacement.get(),
              "Session destructor expires callbacks and exits only its own runtime clone");
        FinishCase("scene_instance_loss_failed_start_and_destructor");
    }
    String JsonString(StringView text)
    {
        String result = "\"";
        for (unsigned char value : text)
        {
            if (value == '"' || value == '\\')
            {
                result += '\\';
                result += static_cast<char>(value);
            }
            else if (value < 32u)
            {
                constexpr char kHex[] = "0123456789abcdef";
                result += "\\u00";
                result += kHex[value >> 4u];
                result += kHex[value & 15u];
            }
            else
            {
                result += static_cast<char>(value);
            }
        }
        return result + '"';
    }
    fs::path ValidateOutput(int argc, char **argv, fs::path &expected)
    {
        if (argc != 4 || StringView(argv[2]) != "--expected-tests")
        {
            throw std::invalid_argument("usage: GameplayPhysicsObservationSmoke <fresh-output> --expected-tests <task-manifest.tests>");
        }
        const fs::path requested = argv[1], supplied = argv[3];
        if (!requested.is_absolute() || !supplied.is_absolute())
        {
            throw std::invalid_argument("output and expected-tests must be absolute");
        }
        const fs::path suite = fs::canonical(L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204");
        expected = fs::canonical(supplied);
        const String task = expected.filename().string();
        const bool valid_task = !task.empty() && task.size() <= 40u && task.front() >= 'a' && task.front() <= 'z' &&
            std::all_of(task.begin(), task.end(), [](unsigned char value)
                { return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '-'; });
        if (!valid_task || expected.parent_path() != suite || !fs::is_directory(expected))
        {
            throw std::invalid_argument("expected-tests must be an existing canonical suite/<single-task> directory");
        }
        const fs::path output = fs::weakly_canonical(requested);
        const fs::path relative = output.lexically_relative(expected);
        String first = relative.empty() ? String{} : relative.begin()->string();
        std::transform(first.begin(), first.end(), first.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." || output == expected ||
            first == "project" || first == "runtime" || fs::exists(output))
        {
            throw std::invalid_argument("output must be fresh inside task tests, outside project/runtime trees");
        }
        return output;
    }
}

int main(int argc, char **argv)
{
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    fs::path output, expected;
    try
    {
        output = ValidateOutput(argc, argv, expected);
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 2;
    }
    fs::create_directories(output / "project/Assets/Scenes");
    fs::create_directories(output / "cache");
    fs::current_path(output);
    const auto project = output / "project/PhysicsSession.ailuproject";
    const auto config = output / "EngineConfig.json";
    std::ofstream(project) << R"({"_file_version":1,"_project_name":"PhysicsSession","_project_guid":"c3311f32-0a13-43da-b50a-98f3c41814c1"})";
    std::ofstream(config) << R"({"None":0,"Default":1,"All":4294967295,"isMultiThreadRender":false,"enable_graphics_job":false})";
    std::cout << "expected_tests=" << expected.generic_string() << " output=" << output.generic_string() << " resource=Gpu\n";
    LogMgr::Init();
    Application::SetEngineConfigPath(config.wstring());
    Application::SetAppCachePath((output / "cache").wstring());
    String failure;
    Application app;
    bool initialized = false;
    Scope<ObservationPipeline> pipeline;
    try
    {
        ApplicationInitContext init;
        init._project_file_path = project.wstring();
        init._enable_audio = false;
        init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
        init._batch = true;
        ApplicationDesc desc;
        desc._window_width = desc._gameview_width = 320u;
        desc._window_height = desc._gameview_height = 180u;
        Check(app.Initialize(desc, init) == 0, "real hidden Application initializes input, SceneMgr and native Physics");
        initialized = true;
        app.SetMultiThreadRendering(false);
        pipeline = MakeScope<ObservationPipeline>();
        Render::RenderPipeline::Register(pipeline.get());
        Default2DAndLifetime();
        FirstPrePhysicsAndGeneration();
        ReusedGuidIsIncomplete();
        TokenLossAndEpoch();
        TruncatedQueue();
        LossAndEpoch2D();
        SceneChangeAndDestructor();
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << "FAIL " << failure << std::endl;
    }
    if (initialized)
    {
        app.WaitForPendingRenderFrame();
        SceneMgr::Get().CloseTemporaryScene();
        SceneMgr::Get().ReleaseRetiredRuntimeScene();
    }
    Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = nullptr;
    Render::RenderPipeline::Register(nullptr);
    pipeline.reset();
    if (Application::Instance() != nullptr)
    {
        app.Finalize();
    }
    LogMgr::Shutdown();
    std::ofstream report(output / "report.json");
    report << "{\"passed\":" << (failure.empty() ? "true" : "false") << ",\"checks\":" << s_checks << ",\"cases\":" << s_cases
           << ",\"failure\":" << JsonString(failure) << ",\"expected_tests\":" << JsonString(expected.generic_string())
           << ",\"output\":" << JsonString(output.generic_string())
           << ",\"resource\":\"Gpu\",\"render_frames\":0,\"capture\":\"NOT_RUN\",\"public_mcp\":\"NOT_RUN\"}\n";
    std::cout << "GameplayPhysicsObservationSmoke " << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks << " cases=" << s_cases << '\n';
    return failure.empty() ? 0 : 1;
}
