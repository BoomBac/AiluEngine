#include "Physics3DInternal.h"
#include "Physics/3D/Physics3DWorld.h"
#include "TerrainPhysicsShape.h"
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <atomic>
#include <limits>
#include <vector>

namespace Ailu
{
    using namespace Physics3DInternal;
    namespace
    {
        std::atomic<uint64_t> sNextWorld = 1;
        constexpr JPH::ObjectLayer kStaticLayer = 0;
        constexpr JPH::ObjectLayer kMovingLayer = 1;
        class Layers final : public JPH::BroadPhaseLayerInterface
        {
        public:
            JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
            JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
            {
                return JPH::BroadPhaseLayer(static_cast<JPH::BroadPhaseLayer::Type>(layer & 1));
            }
        };
        class PairFilter final : public JPH::ObjectLayerPairFilter
        {
        public:
            bool ShouldCollide(JPH::ObjectLayer first, JPH::ObjectLayer second) const override
            {
                return ((first & 1) || (second & 1)) && ((_matrix[first >> 1] & (1u << (second >> 1))) != 0);
            }
            std::array<uint32_t, 32> _matrix = [] { std::array<uint32_t, 32> value; value.fill(~0u); return value; }();
        };
        class BroadFilter final : public JPH::ObjectVsBroadPhaseLayerFilter
        {
        public:
            bool ShouldCollide(JPH::ObjectLayer object, JPH::BroadPhaseLayer broad) const override
            {
                return (object & 1) != 0 || broad == JPH::BroadPhaseLayer(kMovingLayer);
            }
        };
        bool InRange(float value, float minimum, float maximum) { return std::isfinite(value) && value >= minimum && value <= maximum; }
        bool Bounded(const Vector3f &value, float limit)
        {
            return Finite(value) && std::abs(value.x) <= limit && std::abs(value.y) <= limit && std::abs(value.z) <= limit;
        }
        bool ValidPose(const Physics3DPose &pose, JPH::Quat &rotation) { return Bounded(pose._position, 1.0e6f) && ToSdk(pose, rotation); }

        Physics3DResult MakeShape(const Physics3DBodyDesc &desc, JPH::RefConst<JPH::Shape> &shape)
        {
            JPH::Shape::ShapeResult result;
            if (desc._shape == EPhysics3DShape::kBox)
            {
                if (!InRange(desc._half_extents.x, 1.0e-4f, 1.0e4f) || !InRange(desc._half_extents.y, 1.0e-4f, 1.0e4f) ||
                    !InRange(desc._half_extents.z, 1.0e-4f, 1.0e4f))
                    return Error(EPhysics3DError::kInvalidArgument, "Box half extents require 0.0001..10000 metres");
                result = JPH::BoxShapeSettings(ToSdk(desc._half_extents), 0.0f).Create();
            }
            else if (desc._shape == EPhysics3DShape::kSphere || desc._shape == EPhysics3DShape::kCapsule)
            {
                if (!InRange(desc._radius, 1.0e-4f, 1.0e4f))
                    return Error(EPhysics3DError::kInvalidArgument, "Sphere/capsule radius requires 0.0001..10000 metres");
                if (desc._shape == EPhysics3DShape::kSphere) result = JPH::SphereShapeSettings(desc._radius).Create();
                else
                {
                    if (!InRange(desc._cylinder_half_height, 0.0f, 1.0e4f) || desc._capsule_axis > EPhysics3DAxis::kZ)
                        return Error(EPhysics3DError::kInvalidArgument, "Capsule cylinder half height requires 0..10000 metres and a valid axis");
                    result = JPH::CapsuleShapeSettings(desc._cylinder_half_height, desc._radius).Create();
                }
            }
            else return Error(EPhysics3DError::kInvalidArgument, "Unknown Physics3D shape");
            if (result.HasError()) return {EPhysics3DError::kSdk, std::string("Shape creation failed: ") + result.GetError().c_str()};
            shape = result.Get();
            JPH::Quat local_rotation = JPH::Quat::sIdentity();
            if (desc._shape == EPhysics3DShape::kCapsule)
            {
                if (desc._capsule_axis == EPhysics3DAxis::kX) local_rotation = JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), -0.5f * JPH::JPH_PI);
                if (desc._capsule_axis == EPhysics3DAxis::kZ) local_rotation = JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 0.5f * JPH::JPH_PI);
            }
            result = JPH::RotatedTranslatedShapeSettings(ToSdk(desc._center), local_rotation, shape.GetPtr()).Create();
            if (result.HasError()) return {EPhysics3DError::kSdk, std::string("Collider center/axis failed: ") + result.GetError().c_str()};
            shape = result.Get();
            return {};
        }
    }

    struct Physics3DWorld::Impl : JPH::ContactListener
    {
        struct Slot
        {
            JPH::BodyID _id;
            uint64_t _generation = 1;
            EPhysics3DMotion _motion = EPhysics3DMotion::kStatic;
            uint64_t _entity = 0;
            uint8_t _layer = 0;
            uint32_t _mask = ~0u;
            bool _is_trigger = false;
            uint64_t _pose_revision = 0;
            std::unique_ptr<TerrainPhysicsShape> _terrain;
        };
        // Keep the owner's SDK state alive through every world/filter/body destructor.
        std::shared_ptr<Physics3DRuntime::Impl> _runtime;
        Layers _layers;
        PairFilter _pairs;
        BroadFilter _broad;
        std::unique_ptr<JPH::PhysicsSystem> _world;
        std::vector<Slot> _slots;
        uint64_t _token = 0;
        uint32_t _body_count = 0;
        bool _attached = false;
        struct RawContact
        {
            JPH::SubShapeIDPair _key;
            bool _removed = false;
            Physics3DContactEvent _event;
        };
        struct Contact
        {
            Physics3DContactEvent _event;
            std::set<JPH::SubShapeIDPair> _subshapes;
            uint64_t _pose_revision_a = 0;
            uint64_t _pose_revision_b = 0;
        };
        using PairKey = std::pair<uint32_t, uint32_t>;
        std::mutex _contact_mutex;
        std::vector<RawContact> _raw_contacts;
        std::map<PairKey, Contact> _contacts;
        std::vector<Physics3DContactEvent> _events;
        bool _event_overflow = false;
        Slot *FindId(JPH::BodyID id)
        {
            for (auto &slot : _slots) if (slot._id == id) return &slot;
            return nullptr;
        }
        bool AcceptPair(const Slot &a, const Slot &b) const
        {
            return (a._motion == EPhysics3DMotion::kDynamic || b._motion == EPhysics3DMotion::kDynamic) &&
                   (a._mask & (1u << b._layer)) && (b._mask & (1u << a._layer)) &&
                   (_pairs._matrix[a._layer] & (1u << b._layer));
        }
        JPH::ValidateResult OnContactValidate(const JPH::Body &a, const JPH::Body &b, JPH::RVec3Arg, const JPH::CollideShapeResult &) override
        {
            auto *first = FindId(a.GetID());
            auto *second = FindId(b.GetID());
            return first && second && AcceptPair(*first, *second) ? JPH::ValidateResult::AcceptAllContactsForThisBodyPair :
                                                                  JPH::ValidateResult::RejectAllContactsForThisBodyPair;
        }
        void Record(const JPH::Body &a, const JPH::Body &b, const JPH::ContactManifold &manifold)
        {
            RawContact raw;
            raw._key = JPH::SubShapeIDPair(a.GetID(), manifold.mSubShapeID1, b.GetID(), manifold.mSubShapeID2);
            raw._event._world_epoch = _token;
            raw._event._entity_a = a.GetUserData();
            raw._event._entity_b = b.GetUserData();
            raw._event._normal = FromSdk(manifold.mWorldSpaceNormal);
            raw._event._is_trigger = a.IsSensor() || b.IsSensor();
            if (!manifold.mRelativeContactPointsOn1.empty()) raw._event._point = FromSdk(manifold.GetWorldSpaceContactPointOn1(0));
            if (raw._event._entity_b < raw._event._entity_a)
            {
                std::swap(raw._event._entity_a, raw._event._entity_b);
                raw._event._normal = -raw._event._normal;
            }
            std::lock_guard lock(_contact_mutex);
            if (_raw_contacts.size() == _raw_contacts.capacity()) { _event_overflow = true; return; }
            _raw_contacts.push_back(raw); // Capacity is reserved before SDK callbacks; no allocation on SDK worker.
        }
        void OnContactAdded(const JPH::Body &a, const JPH::Body &b, const JPH::ContactManifold &m, JPH::ContactSettings &) override { Record(a, b, m); }
        void OnContactPersisted(const JPH::Body &a, const JPH::Body &b, const JPH::ContactManifold &m, JPH::ContactSettings &) override { Record(a, b, m); }
        void OnContactRemoved(const JPH::SubShapeIDPair &key) override
        {
            std::lock_guard lock(_contact_mutex);
            if (_raw_contacts.size() == _raw_contacts.capacity()) { _event_overflow = true; return; }
            RawContact raw;
            raw._key = key;
            raw._removed = true;
            _raw_contacts.push_back(raw);
        }
        void PushEvent(Physics3DContactEvent event)
        {
            if (_events.size() == _events.capacity()) { _event_overflow = true; return; }
            _events.push_back(event);
        }
        void RemoveContacts(JPH::BodyID id)
        {
            for (auto it = _contacts.begin(); it != _contacts.end();)
            {
                if (it->first.first == id.GetIndexAndSequenceNumber() || it->first.second == id.GetIndexAndSequenceNumber())
                {
                    auto event = it->second._event;
                    event._type = EPhysics3DContactType::kEnd;
                    PushEvent(event);
                    it = _contacts.erase(it);
                }
                else ++it;
            }
        }
        Physics3DResult FinishContacts()
        {
            try
            {
                std::set<PairKey> previous;
                for (const auto &[key, value] : _contacts) previous.insert(key);
                for (const auto &raw : _raw_contacts)
                {
                    PairKey key(raw._key.GetBody1ID().GetIndexAndSequenceNumber(), raw._key.GetBody2ID().GetIndexAndSequenceNumber());
                    if (raw._removed)
                    {
                        if (auto it = _contacts.find(key); it != _contacts.end()) it->second._subshapes.erase(raw._key);
                    }
                    else
                    {
                        auto &contact = _contacts[key];
                        contact._event = raw._event;
                        contact._subshapes.insert(raw._key);
                    }
                }
                _raw_contacts.clear();
                for (auto it = _contacts.begin(); it != _contacts.end();)
                {
                    auto *a = FindId(JPH::BodyID(it->first.first));
                    auto *b = FindId(JPH::BodyID(it->first.second));
                    const bool allowed = a && b && AcceptPair(*a, *b);
                    // Jolt removes cached manifolds on sleep. An unchanged inactive pair remains a gameplay contact.
                    const bool unchanged = allowed && it->second._pose_revision_a == a->_pose_revision &&
                                                       it->second._pose_revision_b == b->_pose_revision;
                    const bool sleeping = unchanged && (a->_motion == EPhysics3DMotion::kStatic || !_world->GetBodyInterface().IsActive(a->_id)) &&
                                                     (b->_motion == EPhysics3DMotion::kStatic || !_world->GetBodyInterface().IsActive(b->_id));
                    auto event = it->second._event;
                    if (!allowed || (it->second._subshapes.empty() && !sleeping))
                    {
                        if (previous.count(it->first)) { event._type = EPhysics3DContactType::kEnd; PushEvent(event); }
                        it = _contacts.erase(it);
                        continue;
                    }
                    it->second._pose_revision_a = a->_pose_revision;
                    it->second._pose_revision_b = b->_pose_revision;
                    event._type = previous.count(it->first) ? EPhysics3DContactType::kStay : EPhysics3DContactType::kBegin;
                    PushEvent(event);
                    ++it;
                }
            }
            catch (const std::bad_alloc &) { _event_overflow = true; }
            if (_event_overflow) return Error(EPhysics3DError::kCapacity, "Contact event capacity/allocation failure; step may have advanced; rebuild world before continuing");
            return {};
        }
        struct QueryFilter final : JPH::BodyFilter
        {
            const Physics3DQueryFilter &_filter;
            QueryFilter(const Physics3DQueryFilter &filter) : _filter(filter) {}
            bool ShouldCollideLocked(const JPH::Body &body) const override
            {
                return (_filter._layer_mask & (1u << (body.GetObjectLayer() >> 1))) &&
                       (_filter._include_triggers || !body.IsSensor()) && body.GetUserData() != _filter._exclude_entity;
            }
        };

        ~Impl()
        {
            if (_world)
            {
                auto &bodies = _world->GetBodyInterface();
                for (auto &slot : _slots)
                {
                    if (slot._id.IsInvalid()) continue;
                    bodies.RemoveBody(slot._id);
                    bodies.DestroyBody(slot._id);
                }
                _body_count = 0;
                _world.reset();
            }
            if (_attached) --_runtime->_world_count;
        }
        Slot *Find(Physics3DBodyHandle handle)
        {
            if (handle._world != _token || handle._slot >= _slots.size()) return nullptr;
            auto &slot = _slots[handle._slot];
            return !slot._id.IsInvalid() && handle._generation == slot._generation ? &slot : nullptr;
        }
        Physics3DResult ReadBounds(JPH::BodyID id, JPH::AABox &bounds) const
        {
            JPH::BodyLockRead body_lock(_world->GetBodyLockInterface(), id);
            if (!body_lock.Succeeded()) return Error(EPhysics3DError::kSdk, "Jolt body lock failed");
            bounds = body_lock.GetBody().GetWorldSpaceBounds();
            return {};
        }
        void ActivateAffectedBodies(JPH::AABox bounds)
        {
            // Sleeping contacts can have a small separation beyond the exact shape AABB.
            bounds.ExpandBy(JPH::Vec3::sReplicate(_world->GetPhysicsSettings().mSpeculativeContactDistance));
            _world->GetBodyInterface().ActivateBodiesInAABox(bounds,
                JPH::SpecifiedBroadPhaseLayerFilter(JPH::BroadPhaseLayer(kMovingLayer)), JPH::ObjectLayerFilter());
        }
        Physics3DResult Lock(std::unique_lock<std::mutex> &lock, bool require_accepting = true) const
        {
            lock = std::unique_lock(_runtime->_mutex, std::try_to_lock);
            if (!lock.owns_lock()) return Error(EPhysics3DError::kBusy, "Physics3D runtime is executing another operation/Step");
            if (require_accepting && !_runtime->_accepting) return Error(EPhysics3DError::kInvalidState, "Physics3D runtime is shutting down");
            return {};
        }
    };

    Physics3DWorld::Physics3DWorld() = default;
    Physics3DWorld::~Physics3DWorld() { Shutdown(); }
    Physics3DResult Physics3DWorld::Initialize(Physics3DRuntime &runtime, const Physics3DWorldDesc &desc)
    {
        if (_impl || !runtime._impl) return Error(EPhysics3DError::kInvalidState, "World needs an initialized runtime and an uninitialized world");
        if (!Bounded(desc._gravity, 1.0e4f) || desc._max_bodies == 0 || desc._max_bodies > 65536 ||
            desc._max_body_pairs == 0 || desc._max_body_pairs > 1048576 || desc._max_contact_constraints == 0 || desc._max_contact_constraints > 1048576)
            return Error(EPhysics3DError::kInvalidArgument, "Invalid world gravity/capacity (bodies 1..65536, pairs/contacts 1..1048576)");
        auto state = runtime._impl;
        std::unique_lock lock(state->_mutex, std::try_to_lock);
        if (!lock.owns_lock()) return Error(EPhysics3DError::kBusy, "Physics3D runtime is busy");
        if (!state->_accepting) return Error(EPhysics3DError::kInvalidState, "Physics3D runtime is shutting down");
        try
        {
            auto candidate = std::make_unique<Impl>();
            candidate->_runtime = state;
            candidate->_slots.resize(desc._max_bodies);
            candidate->_token = sNextWorld.fetch_add(1);
            if (candidate->_token == 0) return Error(EPhysics3DError::kCapacity, "Physics3D world identity exhausted");
            candidate->_world = std::make_unique<JPH::PhysicsSystem>();
            candidate->_world->Init(desc._max_bodies, 0, desc._max_body_pairs, desc._max_contact_constraints,
                                    candidate->_layers, candidate->_broad, candidate->_pairs);
            candidate->_world->SetGravity(ToSdk(desc._gravity));
            candidate->_raw_contacts.reserve(size_t(desc._max_contact_constraints) * 4 + desc._max_bodies);
            candidate->_events.reserve(size_t(desc._max_body_pairs) * 2 + desc._max_bodies);
            candidate->_world->SetContactListener(candidate.get());
            ++state->_world_count;
            candidate->_attached = true;
            _impl = std::move(candidate);
            return {};
        }
        catch (const std::exception &error) { return {EPhysics3DError::kSdk, std::string("World initialization failed: ") + error.what()}; }
    }
    void Physics3DWorld::Shutdown()
    {
        if (!_impl) return;
        auto state = _impl->_runtime;
        std::lock_guard lock(state->_mutex);
        _impl.reset();
    }
    Physics3DResult Physics3DWorld::CreateBody(const Physics3DBodyDesc &desc, Physics3DBodyHandle &handle)
    {
        handle = {};
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result) return result;
        JPH::Quat rotation;
        if (!ValidPose(desc._pose, rotation) || !Bounded(desc._center, 1.0e4f) || !Finite(desc._half_extents) ||
            !std::isfinite(desc._radius) || !std::isfinite(desc._cylinder_half_height) || desc._capsule_axis > EPhysics3DAxis::kZ ||
            desc._motion > EPhysics3DMotion::kKinematic || desc._layer > 31 ||
            !InRange(desc._linear_damping, 0.0f, 1.0f) || !InRange(desc._angular_damping, 0.0f, 1.0f) ||
            (desc._continuous && (desc._motion != EPhysics3DMotion::kDynamic || desc._is_trigger)) ||
            !InRange(desc._mass, desc._motion == EPhysics3DMotion::kStatic ? 0.0f : 1.0e-4f, 1.0e8f) ||
            !InRange(desc._friction, 0.0f, 10.0f) || !InRange(desc._restitution, 0.0f, 1.0f) || !InRange(desc._gravity_scale, -100.0f, 100.0f))
            return Error(EPhysics3DError::kInvalidArgument, "Invalid body pose/center/motion/mass/material/gravity; see Physics3D limits");
        uint32_t slot_index = 0;
        while (slot_index < _impl->_slots.size() && (!_impl->_slots[slot_index]._id.IsInvalid() || _impl->_slots[slot_index]._generation == 0)) ++slot_index;
        if (slot_index == _impl->_slots.size()) return Error(EPhysics3DError::kCapacity, "World body capacity exhausted");
        try
        {
            JPH::RefConst<JPH::Shape> shape;
            result = MakeShape(desc, shape);
            if (!result) return result;
            const auto motion = desc._motion == EPhysics3DMotion::kStatic ? JPH::EMotionType::Static :
                                desc._motion == EPhysics3DMotion::kDynamic ? JPH::EMotionType::Dynamic : JPH::EMotionType::Kinematic;
            JPH::BodyCreationSettings settings(shape.GetPtr(), ToSdk(desc._pose._position), rotation, motion,
                                                JPH::ObjectLayer((desc._layer << 1) | (motion == JPH::EMotionType::Static ? kStaticLayer : kMovingLayer)));
            settings.mIsSensor = desc._is_trigger;
            settings.mMotionQuality = desc._continuous ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
            settings.mLinearDamping = desc._linear_damping;
            settings.mAngularDamping = desc._angular_damping;
            settings.mFriction = desc._friction;
            settings.mRestitution = desc._restitution;
            settings.mGravityFactor = desc._gravity_scale;
            settings.mAllowSleeping = desc._allow_sleeping;
            settings.mUserData = desc._user_data;
            if (motion != JPH::EMotionType::Static)
            {
                settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
                settings.mMassPropertiesOverride.mMass = desc._mass;
                const auto mass = settings.GetMassProperties();
                bool finite_inertia = std::isfinite(mass.mMass);
                for (uint32_t row = 0; row < 4; ++row)
                    for (uint32_t column = 0; column < 4; ++column) finite_inertia &= std::isfinite(mass.mInertia(row, column));
                if (!finite_inertia)
                    return Error(EPhysics3DError::kInvalidArgument, "Shape/mass combination produces invalid inertia");
            }
            auto &bodies = _impl->_world->GetBodyInterface();
            const auto id = bodies.CreateAndAddBody(settings, motion == JPH::EMotionType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
            if (id.IsInvalid()) return Error(EPhysics3DError::kCapacity, "Jolt body capacity exhausted");
            auto &slot = _impl->_slots[slot_index];
            slot._id = id;
            slot._motion = desc._motion;
            slot._entity = desc._user_data;
            slot._layer = desc._layer;
            slot._mask = desc._mask;
            slot._is_trigger = desc._is_trigger;
            ++_impl->_body_count;
            handle = {_impl->_token, slot._generation, slot_index};
            return {};
        }
        catch (const std::exception &error) { return {EPhysics3DError::kSdk, std::string("Body creation failed: ") + error.what()}; }
    }
    Physics3DResult Physics3DWorld::SynchronizeTerrain(const TerrainData &data, const Math::Vector3f &translation, u64 owner,
                                                     Physics3DBodyHandle &handle, Physics3DTerrainBuildStats &stats)
    {
        if (!_impl)
            return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        if (!Bounded(translation, 1.0e6f))
            return Error(EPhysics3DError::kInvalidArgument, "Terrain requires finite bounded world translation");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result)
            return result;
        auto *existing = handle.IsValid() ? _impl->Find(handle) : nullptr;
        if (handle.IsValid() && (!existing || !existing->_terrain || existing->_entity != owner))
            return Error(EPhysics3DError::kInvalidHandle, "Terrain update needs its original live terrain body handle");
        u32 slot_index = existing ? handle._slot : 0u;
        if (!existing)
        {
            while (slot_index < _impl->_slots.size() && (!_impl->_slots[slot_index]._id.IsInvalid() || _impl->_slots[slot_index]._generation == 0u))
                ++slot_index;
            if (slot_index == _impl->_slots.size())
                return Error(EPhysics3DError::kCapacity, "World body capacity exhausted");
        }
        try
        {
            auto candidate = std::make_unique<TerrainPhysicsShape>();
            result = BuildTerrainPhysicsShape(data, existing ? existing->_terrain.get() : nullptr, *candidate);
            if (!result)
                return result;
            auto &bodies = _impl->_world->GetBodyInterface();
            auto &slot = _impl->_slots[slot_index];
            JPH::AABox affected_bounds;
            if (existing)
            {
                result = _impl->ReadBounds(slot._id, affected_bounds);
                if (!result)
                    return result;
                _impl->RemoveContacts(slot._id);
                bodies.SetShape(slot._id, candidate->_compound.GetPtr(), false, JPH::EActivation::DontActivate);
                bodies.SetPositionAndRotation(slot._id, ToSdk(translation), JPH::Quat::sIdentity(), JPH::EActivation::DontActivate);
                ++slot._pose_revision;
            }
            else
            {
                JPH::BodyCreationSettings settings(candidate->_compound.GetPtr(), ToSdk(translation), JPH::Quat::sIdentity(),
                                                    JPH::EMotionType::Static, kStaticLayer);
                settings.mUserData = owner;
                settings.mFriction = 0.5f;
                const auto id = bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
                if (id.IsInvalid())
                    return Error(EPhysics3DError::kCapacity, "Jolt terrain body capacity exhausted");
                slot._id = id;
                slot._motion = EPhysics3DMotion::kStatic;
                slot._entity = owner;
                slot._layer = 0u;
                slot._mask = ~0u;
                slot._is_trigger = false;
                ++_impl->_body_count;
                handle = {_impl->_token, slot._generation, slot_index};
            }
            const auto completed = candidate->_stats;
            slot._terrain = std::move(candidate);
            JPH::AABox new_bounds;
            if (_impl->ReadBounds(slot._id, new_bounds))
            {
                if (existing)
                    new_bounds.Encapsulate(affected_bounds);
                _impl->ActivateAffectedBodies(new_bounds);
            }
            stats = completed;
            return {};
        }
        catch (const std::bad_alloc &)
        {
            return Error(EPhysics3DError::kCapacity, "Terrain collision allocation failed before installation");
        }
        catch (const std::exception &error)
        {
            return {EPhysics3DError::kSdk, "Terrain collision creation failed: " + std::string(error.what())};
        }
    }

    Physics3DResult Physics3DWorld::DestroyBody(Physics3DBodyHandle handle)
    {
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock, false);
        if (!result) return result;
        auto *slot = _impl->Find(handle);
        if (!slot) return Error(EPhysics3DError::kInvalidHandle, "Body handle is stale or belongs to another world");
        JPH::AABox old_bounds;
        const bool was_static = slot->_motion == EPhysics3DMotion::kStatic;
        if (was_static)
        {
            result = _impl->ReadBounds(slot->_id, old_bounds);
            if (!result) return result;
        }
        auto &bodies = _impl->_world->GetBodyInterface();
        _impl->RemoveContacts(slot->_id);
        bodies.RemoveBody(slot->_id);
        bodies.DestroyBody(slot->_id);
        slot->_terrain.reset();
        slot->_id = JPH::BodyID();
        ++slot->_generation; // Wrapped slots retire instead of aliasing an old handle.
        --_impl->_body_count;
        if (was_static) _impl->ActivateAffectedBodies(old_bounds);
        return {};
    }
    Physics3DResult Physics3DWorld::Step(float fixed_delta_time)
    {
        if (!InRange(fixed_delta_time, 1.0e-6f, 1.0f)) return Error(EPhysics3DError::kInvalidArgument, "Step dt requires 0.000001..1 finite seconds");
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result) return result;
        if (_impl->_event_overflow) return Error(EPhysics3DError::kInvalidState, "Contact event stream failed; rebuild world before stepping");
        auto &state = *_impl->_runtime;
        state._scratch->_fallback_count = 0;
        const auto errors_before = Physics3DRuntime::GetSdkErrorCount();
#ifdef AILU_PHYSICS3D_TEST_FAULTS
        Physics3DTestCheckpoint(4);
#endif
        const auto errors = _impl->_world->Update(fixed_delta_time, 1, state._scratch.get(), state._jobs.get());
        result = _impl->FinishContacts();
        if (!result) return result;
        if (errors != JPH::EPhysicsUpdateError::None || state._scratch->_fallback_count != 0)
            return {EPhysics3DError::kCapacity, "Step completed with capacity overflow; world may have advanced; SDK flags=" +
                std::to_string(static_cast<uint32_t>(errors)) + ", scratch fallback allocations=" + std::to_string(state._scratch->_fallback_count)};
        if (Physics3DRuntime::GetSdkErrorCount() != errors_before) return Error(EPhysics3DError::kSdk, "SDK reported an error during Step; world may have advanced");
        return {};
    }
    Physics3DResult Physics3DWorld::ReadPose(Physics3DBodyHandle handle, Physics3DPose &pose) const
    {
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock, false);
        if (!result) return result;
        const auto *slot = _impl->Find(handle);
        if (!slot) return Error(EPhysics3DError::kInvalidHandle, "Body handle is stale or belongs to another world");
        JPH::RVec3 position;
        JPH::Quat rotation;
        _impl->_world->GetBodyInterface().GetPositionAndRotation(slot->_id, position, rotation);
        pose._position = FromSdk(position);
        pose._rotation = Math::Quaternion(rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW());
        return {};
    }
    Physics3DResult Physics3DWorld::SetPose(Physics3DBodyHandle handle, const Physics3DPose &pose, bool activate)
    {
        JPH::Quat rotation;
        if (!ValidPose(pose, rotation)) return Error(EPhysics3DError::kInvalidArgument, "Invalid origin pose/quaternion");
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result) return result;
        auto *slot = _impl->Find(handle);
        if (!slot) return Error(EPhysics3DError::kInvalidHandle, "Body handle is stale or belongs to another world");
        JPH::AABox affected_bounds;
        const bool wake_neighbors = activate && slot->_motion == EPhysics3DMotion::kStatic;
        if (wake_neighbors)
        {
            result = _impl->ReadBounds(slot->_id, affected_bounds);
            if (!result) return result;
        }
        _impl->_world->GetBodyInterface().SetPositionAndRotation(slot->_id, ToSdk(pose._position), rotation,
                                                                activate ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        ++slot->_pose_revision; // A non-waking teleport must not retain a sleeping contact at the old pose.
        if (wake_neighbors)
        {
            JPH::AABox new_bounds;
            result = _impl->ReadBounds(slot->_id, new_bounds);
            if (!result) return result;
            affected_bounds.Encapsulate(new_bounds);
            _impl->ActivateAffectedBodies(affected_bounds);
        }
        return {};
    }
    Physics3DResult Physics3DWorld::MoveKinematic(Physics3DBodyHandle handle, const Physics3DPose &target_pose, float fixed_delta_time)
    {
        JPH::Quat rotation;
        if (!ValidPose(target_pose, rotation) || !InRange(fixed_delta_time, 1.0e-6f, 1.0f))
            return Error(EPhysics3DError::kInvalidArgument, "Kinematic target requires a valid pose and dt 0.000001..1 seconds");
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result) return result;
        const auto *slot = _impl->Find(handle);
        if (!slot) return Error(EPhysics3DError::kInvalidHandle, "Body handle is stale or belongs to another world");
        if (slot->_motion != EPhysics3DMotion::kKinematic)
            return Error(EPhysics3DError::kInvalidArgument, "MoveKinematic requires a Kinematic body");
        _impl->_world->GetBodyInterface().MoveKinematic(slot->_id, ToSdk(target_pose._position), rotation, fixed_delta_time);
        return {};
    }
    Physics3DResult Physics3DWorld::AddForce(Physics3DBodyHandle handle, const Vector3f &force, const Vector3f &torque)
    {
        if (!Bounded(force, 1.0e12f) || !Bounded(torque, 1.0e12f))
            return Error(EPhysics3DError::kInvalidArgument, "Force/torque components require finite magnitudes <= 1e12 N/N*m");
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result) return result;
        const auto *slot = _impl->Find(handle);
        if (!slot) return Error(EPhysics3DError::kInvalidHandle, "Body handle is stale or belongs to another world");
        if (slot->_motion != EPhysics3DMotion::kDynamic)
            return Error(EPhysics3DError::kInvalidArgument, "Force/torque requires a Dynamic body");
        {
            JPH::BodyLockRead body_lock(_impl->_world->GetBodyLockInterface(), slot->_id);
            if (!body_lock.Succeeded()) return Error(EPhysics3DError::kSdk, "Jolt body lock failed");
            const auto &body = body_lock.GetBody();
            if (!Bounded(FromSdk(body.GetAccumulatedForce()) + force, 1.0e12f) ||
                !Bounded(FromSdk(body.GetAccumulatedTorque()) + torque, 1.0e12f))
                return Error(EPhysics3DError::kInvalidArgument, "Accumulated force/torque exceeds the component limit 1e12 N/N*m");
        }
        _impl->_world->GetBodyInterface().AddForceAndTorque(slot->_id, ToSdk(force), ToSdk(torque));
        return {};
    }
    Physics3DResult Physics3DWorld::ReadVelocity(Physics3DBodyHandle handle, Vector3f &linear, Vector3f &angular) const
    {
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock, false);
        if (!result) return result;
        const auto *slot = _impl->Find(handle);
        if (!slot) return Error(EPhysics3DError::kInvalidHandle, "Body handle is stale or belongs to another world");
        JPH::Vec3 sdk_linear, sdk_angular;
        _impl->_world->GetBodyInterface().GetLinearAndAngularVelocity(slot->_id, sdk_linear, sdk_angular);
        linear = FromSdk(sdk_linear);
        angular = FromSdk(sdk_angular);
        return {};
    }
    Physics3DResult Physics3DWorld::SetVelocity(Physics3DBodyHandle handle, const Vector3f &linear, const Vector3f &angular, bool activate)
    {
        if (!Bounded(linear, 500.0f) || !Bounded(angular, 0.25f * JPH::JPH_PI * 60.0f))
            return Error(EPhysics3DError::kInvalidArgument, "Invalid velocity (linear component limit 500 m/s, angular 15*pi rad/s)");
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result) return result;
        const auto *slot = _impl->Find(handle);
        if (!slot) return Error(EPhysics3DError::kInvalidHandle, "Body handle is stale or belongs to another world");
        if (slot->_motion == EPhysics3DMotion::kStatic) return Error(EPhysics3DError::kInvalidArgument, "Static bodies cannot have velocity");
        {
            JPH::BodyLockWrite body_lock(_impl->_world->GetBodyLockInterface(), slot->_id);
            if (!body_lock.Succeeded()) return Error(EPhysics3DError::kSdk, "Jolt body lock failed");
            body_lock.GetBody().SetLinearVelocityClamped(ToSdk(linear));
            body_lock.GetBody().SetAngularVelocityClamped(ToSdk(angular));
        }
        if (activate) _impl->_world->GetBodyInterface().ActivateBody(slot->_id);
        return {};
    }
    Physics3DResult Physics3DWorld::IsSleeping(Physics3DBodyHandle handle, bool &sleeping) const
    {
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock, false);
        if (!result) return result;
        const auto *slot = _impl->Find(handle);
        if (!slot) return Error(EPhysics3DError::kInvalidHandle, "Body handle is stale or belongs to another world");
        sleeping = !_impl->_world->GetBodyInterface().IsActive(slot->_id);
        return {};
    }
    Physics3DResult Physics3DWorld::AddImpulse(Physics3DBodyHandle handle, const Vector3f &impulse)
    {
        if (!Bounded(impulse, 1.0e12f)) return Error(EPhysics3DError::kInvalidArgument, "Impulse requires finite components <= 1e12 N*s");
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result) return result;
        auto *slot = _impl->Find(handle);
        if (!slot) return Error(EPhysics3DError::kInvalidHandle, "Body handle is stale or belongs to another world");
        if (slot->_motion != EPhysics3DMotion::kDynamic) return Error(EPhysics3DError::kInvalidArgument, "Impulse requires Dynamic body");
        _impl->_world->GetBodyInterface().AddImpulse(slot->_id, ToSdk(impulse));
        return {};
    }
    Physics3DResult Physics3DWorld::Wake(Physics3DBodyHandle handle)
    {
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result) return result;
        auto *slot = _impl->Find(handle);
        if (!slot) return Error(EPhysics3DError::kInvalidHandle, "Body handle is stale or belongs to another world");
        if (slot->_motion == EPhysics3DMotion::kStatic) return Error(EPhysics3DError::kInvalidArgument, "Cannot wake Static body");
        _impl->_world->GetBodyInterface().ActivateBody(slot->_id);
        return {};
    }
    Physics3DResult Physics3DWorld::SetLayerCollision(uint8_t first, uint8_t second, bool enabled)
    {
        if (first > 31 || second > 31) return Error(EPhysics3DError::kInvalidArgument, "Layer indices require 0..31");
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result) return result;
        const auto old = _impl->_pairs._matrix[first];
        if (enabled) { _impl->_pairs._matrix[first] |= 1u << second; _impl->_pairs._matrix[second] |= 1u << first; }
        else { _impl->_pairs._matrix[first] &= ~(1u << second); _impl->_pairs._matrix[second] &= ~(1u << first); }
        if (old != _impl->_pairs._matrix[first])
        {
            auto &bodies = _impl->_world->GetBodyInterface();
            for (const auto &slot : _impl->_slots)
            {
                if (slot._id.IsInvalid()) continue;
                bodies.InvalidateContactCache(slot._id);
                if (slot._motion != EPhysics3DMotion::kStatic) bodies.ActivateBody(slot._id);
            }
        }
        return {};
    }
    Physics3DResult Physics3DWorld::DrainEvents(std::vector<Physics3DContactEvent> &events)
    {
        events.clear();
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock, false);
        if (!result) return result;
        if (_impl->_event_overflow) return Error(EPhysics3DError::kCapacity, "Contact stream capacity/allocation failure; rebuild world");
        try
        {
            std::stable_sort(_impl->_events.begin(), _impl->_events.end(), [](const auto &a, const auto &b)
            {
                return a._entity_a != b._entity_a ? a._entity_a < b._entity_a : a._entity_b < b._entity_b;
            });
            events.assign(_impl->_events.begin(), _impl->_events.end());
            _impl->_events.clear();
        }
        catch (const std::bad_alloc &) { return Error(EPhysics3DError::kCapacity, "Contact drain allocation failed; events retained"); }
        return {};
    }
    void Physics3DWorld::CancelEvents()
    {
        if (!_impl) return;
        std::lock_guard lock(_impl->_runtime->_mutex);
        _impl->_contacts.clear();
        _impl->_raw_contacts.clear();
        _impl->_events.clear();
    }
    namespace
    {
        bool QueryDirection(const Vector3f &origin, const Vector3f &direction, float max_distance, JPH::Vec3 &delta)
        {
            const double norm = std::sqrt(double(direction.x) * direction.x + double(direction.y) * direction.y + double(direction.z) * direction.z);
            if (!Bounded(origin, 1.0e6f) || !Finite(direction) || !std::isfinite(norm) || norm == 0 || !InRange(max_distance, 0, 1.0e6f)) return false;
            delta = JPH::Vec3(float(direction.x / norm), float(direction.y / norm), float(direction.z / norm)) * max_distance;
            return true;
        }
        bool Nearer(float distance, uint64_t entity, const Physics3DQueryHit &hit)
        {
            return !hit._hit || distance < hit._distance || (distance == hit._distance && entity < hit._entity);
        }
    }
    Physics3DResult Physics3DWorld::Raycast(const Vector3f &origin, const Vector3f &direction, float max_distance,
                                           const Physics3DQueryFilter &filter, Physics3DQueryHit &hit) const
    {
        hit = {};
        JPH::Vec3 delta;
        if (!QueryDirection(origin, direction, max_distance, delta)) return Error(EPhysics3DError::kInvalidArgument, "Invalid ray origin/direction/distance");
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock, false);
        if (!result || filter._layer_mask == 0) return result;
        try
        {
            const Impl::QueryFilter body_filter(filter);
            const JPH::RRayCast ray(ToSdk(origin), delta);
            JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
            _impl->_world->GetNarrowPhaseQuery().CastRay(ray, JPH::RayCastSettings(), collector, {}, {}, body_filter);
            for (const auto &value : collector.mHits)
            {
                JPH::BodyLockRead body_lock(_impl->_world->GetBodyLockInterface(), value.mBodyID);
                if (!body_lock.Succeeded()) return Error(EPhysics3DError::kSdk, "Query body lock failed");
                const auto &body = body_lock.GetBody();
                const float distance = value.mFraction * max_distance;
                if (!Nearer(distance, body.GetUserData(), hit)) continue;
                hit._hit = true;
                hit._entity = body.GetUserData();
                hit._distance = distance;
                hit._point = FromSdk(ray.GetPointOnRay(value.mFraction));
                hit._initial_overlap = value.mFraction == 0;
                hit._normal = hit._initial_overlap ? Vector3f(0) : FromSdk(body.GetWorldSpaceSurfaceNormal(value.mSubShapeID2, ToSdk(hit._point)));
            }
            return {};
        }
        catch (const std::bad_alloc &) { hit = {}; return Error(EPhysics3DError::kCapacity, "Ray query allocation failed"); }
    }
    Physics3DResult Physics3DWorld::OverlapBox(const Physics3DPose &pose, const Vector3f &half_extents, const Physics3DQueryFilter &filter,
                                              std::vector<uint64_t> &entities) const
    {
        entities.clear();
        JPH::Quat rotation;
        if (!ValidPose(pose, rotation) || !InRange(half_extents.x, 1.0e-4f, 1.0e4f) || !InRange(half_extents.y, 1.0e-4f, 1.0e4f) ||
            !InRange(half_extents.z, 1.0e-4f, 1.0e4f)) return Error(EPhysics3DError::kInvalidArgument, "Invalid overlap box pose/half extents");
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock, false);
        if (!result || filter._layer_mask == 0) return result;
        try
        {
            JPH::BoxShape box(ToSdk(half_extents), 0);
            JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
            const Impl::QueryFilter body_filter(filter);
            JPH::CollideShapeSettings settings;
            settings.mMaxSeparationDistance = 0;
            _impl->_world->GetNarrowPhaseQuery().CollideShape(&box, JPH::Vec3::sReplicate(1),
                JPH::RMat44::sRotationTranslation(rotation, ToSdk(pose._position)), settings, JPH::RVec3::sZero(), collector, {}, {}, body_filter);
            for (const auto &value : collector.mHits)
            {
                JPH::BodyLockRead body_lock(_impl->_world->GetBodyLockInterface(), value.mBodyID2);
                if (!body_lock.Succeeded()) return Error(EPhysics3DError::kSdk, "Query body lock failed");
                entities.push_back(body_lock.GetBody().GetUserData());
            }
            std::sort(entities.begin(), entities.end());
            entities.erase(std::unique(entities.begin(), entities.end()), entities.end());
            return {};
        }
        catch (const std::bad_alloc &) { entities.clear(); return Error(EPhysics3DError::kCapacity, "Overlap query allocation failed"); }
    }
    Physics3DResult Physics3DWorld::SphereCast(const Vector3f &center, float radius, const Vector3f &direction, float max_distance,
                                              const Physics3DQueryFilter &filter, Physics3DQueryHit &hit) const
    {
        hit = {};
        JPH::Vec3 delta;
        if (!QueryDirection(center, direction, max_distance, delta) || !InRange(radius, 1.0e-4f, 1.0e4f))
            return Error(EPhysics3DError::kInvalidArgument, "Invalid sphere cast center/radius/direction/distance");
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock, false);
        if (!result || filter._layer_mask == 0) return result;
        try
        {
            JPH::SphereShape sphere(radius);
            const Impl::QueryFilter body_filter(filter);
            const JPH::RShapeCast cast(&sphere, JPH::Vec3::sReplicate(1), JPH::RMat44::sTranslation(ToSdk(center)), delta);
            JPH::ShapeCastSettings settings;
            settings.mBackFaceModeConvex = JPH::EBackFaceMode::CollideWithBackFaces;
            settings.mReturnDeepestPoint = true;
            JPH::AllHitCollisionCollector<JPH::CastShapeCollector> collector;
            _impl->_world->GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, {}, body_filter);
            for (const auto &value : collector.mHits)
            {
                JPH::BodyLockRead body_lock(_impl->_world->GetBodyLockInterface(), value.mBodyID2);
                if (!body_lock.Succeeded()) return Error(EPhysics3DError::kSdk, "Query body lock failed");
                const auto &body = body_lock.GetBody();
                const float distance = value.mFraction * max_distance;
                if (!Nearer(distance, body.GetUserData(), hit)) continue;
                hit._hit = true;
                hit._entity = body.GetUserData();
                hit._distance = distance;
                hit._point = FromSdk(value.mContactPointOn2);
                hit._initial_overlap = value.mFraction == 0;
                hit._normal = hit._initial_overlap ? Vector3f(0) : -FromSdk(value.mPenetrationAxis.NormalizedOr(JPH::Vec3::sZero()));
            }
            return {};
        }
        catch (const std::bad_alloc &) { hit = {}; return Error(EPhysics3DError::kCapacity, "Sphere cast allocation failed"); }
    }
    uint32_t Physics3DWorld::GetBodyCount() const
    {
        if (!_impl) return 0;
        std::lock_guard lock(_impl->_runtime->_mutex);
        return _impl->_body_count;
    }
    bool Physics3DWorld::IsInitialized() const { return _impl != nullptr; }
}
