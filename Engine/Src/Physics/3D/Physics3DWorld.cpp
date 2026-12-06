#include "Physics/3D/Physics3DWorld.h"
#include "Framework/Common/Log.h"
#include "Physics3DInternal.h"
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <limits>
#include <map>
#include <set>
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
                result = JPH::BoxShapeSettings(ToSdk(desc._half_extents), 0.0f).Create();
            }
            else if (desc._shape == EPhysics3DShape::kSphere || desc._shape == EPhysics3DShape::kCapsule)
            {
                if (desc._shape == EPhysics3DShape::kSphere) result = JPH::SphereShapeSettings(desc._radius).Create();
                else
                {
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

        struct CharacterSlot
        {
            std::unique_ptr<JPH::CharacterVirtual> _character;
            Physics3DCharacterDesc _config;
            Vector3f _last_intent = Vector3f(0);
            uint64_t _generation = 1;
            uint64_t _updates = 0;
            bool _contacts_current = false;
            bool _support_refresh_pending = true;
            bool _failed = false;
        };
        uint32_t _character_capacity = 64;
        std::vector<CharacterSlot> _characters;// Lazily allocated on first character; bounded slots, no SDK handles in ECS.
        void InvalidateCharacterContacts(bool support_refresh = true)
        {
            for (auto &slot: _characters)
            {
                slot._contacts_current = false;
                slot._support_refresh_pending |= support_refresh;
            }
        }
        CharacterSlot *FindCharacter(Physics3DCharacterHandle handle)
        {
            if (handle._world != _token || handle._slot >= _characters.size())
            {
                return nullptr;
            }
            auto &slot = _characters[handle._slot];
            return slot._character && slot._generation == handle._generation ? &slot : nullptr;
        }
        struct CharacterFilter final : JPH::BodyFilter
        {
            const Impl &_owner;
            const Physics3DCharacterDesc &_config;
            bool _include_sensors;
            CharacterFilter(const Impl &owner, const Physics3DCharacterDesc &config, bool include_sensors = true)
                : _owner(owner), _config(config), _include_sensors(include_sensors)
            {
            }
            bool ShouldCollideLocked(const JPH::Body &body) const override
            {
                for (const auto &slot: _owner._slots)
                {
                    if (slot._id == body.GetID())
                    {
                        return (_include_sensors || !body.IsSensor()) && (_config._mask & (1u << slot._layer)) && (slot._mask & (1u << _config._layer)) &&
                               (_owner._pairs._matrix[_config._layer] & (1u << slot._layer));
                    }
                }
                return false;
            }
        };
        ~Impl()
        {
            _characters.clear();// CharacterVirtual borrows PhysicsSystem; release it before any World/SDK owner.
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
        if (desc._max_characters == 0 || desc._max_characters > 128)
        {
            return Error(EPhysics3DError::kInvalidArgument, "Character capacity requires1..128");
        }
        auto state = runtime._impl;
        std::unique_lock lock(state->_mutex, std::try_to_lock);
        if (!lock.owns_lock()) return Error(EPhysics3DError::kBusy, "Physics3D runtime is busy");
        if (!state->_accepting) return Error(EPhysics3DError::kInvalidState, "Physics3D runtime is shutting down");
        try
        {
            auto candidate = std::make_unique<Impl>();
            candidate->_runtime = state;
            candidate->_slots.resize(desc._max_bodies);
            candidate->_character_capacity = desc._max_characters;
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
    Physics3DResult Physics3DWorld::ValidateDescription(const Physics3DBodyDesc &desc, std::string *property_path)
    {
        if (property_path)
            property_path->clear();
        const auto invalid = [&](const char *path, const char *message)
        {
            if (property_path)
                *property_path = path;
            return Error(EPhysics3DError::kInvalidArgument, message);
        };
        JPH::Quat rotation;
        if (!ValidPose(desc._pose, rotation))
            return invalid("pose", "Invalid body origin pose/quaternion");
        if (!Bounded(desc._center, 1.0e4f))
            return invalid("_center", "Collider center requires finite -10000..10000 metres");
        if (!Finite(desc._half_extents) || !std::isfinite(desc._radius) || !std::isfinite(desc._cylinder_half_height) ||
            desc._capsule_axis > EPhysics3DAxis::kZ)
            return invalid("_param", "Invalid finite shape dimensions/axis");
        if (desc._shape == EPhysics3DShape::kBox)
        {
            if (!InRange(desc._half_extents.x, 1.0e-4f, 1.0e4f) || !InRange(desc._half_extents.y, 1.0e-4f, 1.0e4f) ||
                !InRange(desc._half_extents.z, 1.0e-4f, 1.0e4f))
                return invalid("_param", "Box half extents require 0.0001..10000 metres");
        }
        else if (desc._shape == EPhysics3DShape::kSphere || desc._shape == EPhysics3DShape::kCapsule)
        {
            if (!InRange(desc._radius, 1.0e-4f, 1.0e4f))
                return invalid("_param.x", "Sphere/capsule radius requires 0.0001..10000 metres");
            if (desc._shape == EPhysics3DShape::kCapsule && !InRange(desc._cylinder_half_height, 0.0f, 1.0e4f))
                return invalid("_param.y", "Capsule cylinder half height requires 0..10000 metres");
        }
        else
            return invalid("_type", "Unknown Physics3D shape");
        if (desc._motion > EPhysics3DMotion::kKinematic)
            return invalid("_motion", "Unknown Physics3D motion");
        if (desc._layer > 31)
            return invalid("_layer", "Collider layer must be 0..31");
        if (!InRange(desc._linear_damping, 0.0f, 1.0f) || !InRange(desc._angular_damping, 0.0f, 1.0f))
            return invalid("damping", "Body damping requires 0..1");
        if (desc._continuous && (desc._motion != EPhysics3DMotion::kDynamic || desc._is_trigger))
            return invalid("_continuous", "CCD requires a Dynamic solid body");
        if (!InRange(desc._mass, desc._motion == EPhysics3DMotion::kStatic ? 0.0f : 1.0e-4f, 1.0e8f))
            return invalid("_mass", "Mass outside supported range for motion");
        if (!InRange(desc._friction, 0.0f, 10.0f))
            return invalid("_friction", "Friction requires 0..10");
        if (!InRange(desc._restitution, 0.0f, 1.0f))
            return invalid("_restitution", "Restitution requires 0..1");
        if (!InRange(desc._gravity_scale, -100.0f, 100.0f))
            return invalid("_gravity_scale", "Gravity scale requires -100..100");
        return {};
    }
    Physics3DResult Physics3DWorld::CreateBody(const Physics3DBodyDesc &desc, Physics3DBodyHandle &handle)
    {
        handle = {};
        if (!_impl) return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result) return result;
        JPH::Quat rotation;
        result = ValidateDescription(desc);
        if (!result)
            return result;
        ToSdk(desc._pose, rotation);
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
            _impl->InvalidateCharacterContacts();
            handle = {_impl->_token, slot._generation, slot_index};
            return {};
        }
        catch (const std::exception &error) { return {EPhysics3DError::kSdk, std::string("Body creation failed: ") + error.what()}; }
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
        slot->_id = JPH::BodyID();
        ++slot->_generation; // Wrapped slots retire instead of aliasing an old handle.
        --_impl->_body_count;
        _impl->InvalidateCharacterContacts();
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
        _impl->InvalidateCharacterContacts(false);// Ordinary stepping invalidates proof, not completed SDK stair-transition support.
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
        ++slot->_pose_revision;
        _impl->InvalidateCharacterContacts();// A non-waking teleport must not retain a sleeping contact at the old pose.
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
    Physics3DResult Physics3DWorld::ValidateCharacterDescription(const Physics3DCharacterDesc &description)
    {
        const auto &rotation = description._pose._rotation;
        const double norm = std::sqrt(double(rotation.x) * rotation.x + double(rotation.y) * rotation.y + double(rotation.z) * rotation.z +
                                      double(rotation.w) * rotation.w);
        if (!Bounded(description._pose._position, 1e6f) || !std::isfinite(norm) || norm == 0 || std::abs(rotation.x / norm) > 1e-6 ||
            std::abs(rotation.z / norm) > 1e-6)
        {
            return Error(EPhysics3DError::kInvalidArgument, "Character requires finite bounded origin and Y-up yaw rotation");
        }
        if (!Bounded(description._center, 10000) || !InRange(description._radius, 0.001f, 100) || !InRange(description._cylinder_half_height, 0, 100) ||
            !InRange(description._step_height, 0, 2) || !InRange(description._max_slope_degrees, 1, 89) || !InRange(description._gravity, 0, 1000) ||
            !InRange(description._max_speed, 0, 50) || !InRange(description._jump_speed, 0, 50) || description._layer > 31)
        {
            return Error(EPhysics3DError::kInvalidArgument, "Invalid character dimensions, movement limits, gravity, slope or layer");
        }
        return {};
    }
    Physics3DResult Physics3DWorld::CreateCharacter(const Physics3DCharacterDesc &description, Physics3DCharacterHandle &handle)
    {
        auto result = ValidateCharacterDescription(description);
        if (!result)
        {
            return result;
        }
        if (!_impl)
        {
            return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        }
        std::unique_lock<std::mutex> lock;
        result = _impl->Lock(lock);
        if (!result)
        {
            return result;
        }
        try
        {
            if (_impl->_characters.empty())
            {
                _impl->_characters.resize(_impl->_character_capacity);
            }
            for (uint32_t index = 0; index < _impl->_characters.size(); ++index)
            {
                auto &slot = _impl->_characters[index];
                if (slot._character || slot._generation == UINT64_MAX)
                {
                    continue;
                }
                Physics3DBodyDesc shape_description;
                shape_description._shape = EPhysics3DShape::kCapsule;
                shape_description._radius = description._radius;
                shape_description._cylinder_half_height = description._cylinder_half_height;
                shape_description._center = description._center;
                JPH::RefConst<JPH::Shape> shape;
                result = MakeShape(shape_description, shape);
                if (!result)
                {
                    return result;
                }
                JPH::CharacterVirtualSettings settings;
                settings.mShape = shape;
                settings.mUp = JPH::Vec3::sAxisY();
                settings.mMaxSlopeAngle = JPH::DegreesToRadians(description._max_slope_degrees);
                settings.mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisY(), -(description._center.y - description._cylinder_half_height));
                settings.mMaxStrength = 0;// No promise of dynamic pushing; no inner/proxy body or second pose owner.
                settings.mMaxNumHits = 128;
                JPH::Quat rotation;
                ToSdk(description._pose, rotation);
                auto candidate = std::make_unique<JPH::CharacterVirtual>(&settings, ToSdk(description._pose._position), rotation, description._user_data,
                                                                         _impl->_world.get());
                const Impl::CharacterFilter support_filter(*_impl, description, false);
                auto &scratch = *_impl->_runtime->_scratch;
                scratch._fallback_count = 0;
                const auto errors_before = Physics3DRuntime::GetSdkErrorCount();
                candidate->RefreshContacts({}, {}, support_filter, {}, scratch);
                if (candidate->GetMaxHitsExceeded() || scratch._fallback_count != 0)
                {
                    return Error(EPhysics3DError::kCapacity, "Character initial contacts exceeded bounded capacity");
                }
                if (Physics3DRuntime::GetSdkErrorCount() != errors_before)
                {
                    return Error(EPhysics3DError::kSdk, "SDK reported an error creating character contacts");
                }
                slot._config = description;
                slot._last_intent = Vector3f(0);
                slot._updates = 0;
                slot._contacts_current = true;
                slot._support_refresh_pending = false;
                slot._failed = false;
                slot._character = std::move(candidate);
                handle = {_impl->_token, slot._generation, index};
                return {};
            }
            return Error(EPhysics3DError::kCapacity, "Configured character capacity exhausted");
        }
        catch (const std::bad_alloc &)
        {
            return Error(EPhysics3DError::kCapacity, "Character allocation failed");
        }
    }
    Physics3DResult Physics3DWorld::DestroyCharacter(Physics3DCharacterHandle handle)
    {
        if (!_impl)
        {
            return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        }
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock, false);
        if (!result)
        {
            return result;
        }
        auto *slot = _impl->FindCharacter(handle);
        if (!slot)
        {
            return Error(EPhysics3DError::kInvalidHandle, "Character handle is stale or belongs to another World");
        }
        slot->_character.reset();
        ++slot->_generation;// UINT64_MAX retires the slot before generation can wrap.
        slot->_last_intent = Vector3f(0);
        slot->_updates = 0;
        return {};
    }
    Physics3DResult Physics3DWorld::UpdateCharacter(Physics3DCharacterHandle handle, const Physics3DCharacterIntent &intent, float fixed_delta_time)
    {
        if (!InRange(fixed_delta_time, 1e-6f, 1) || !Finite(intent._horizontal_velocity) || intent._horizontal_velocity.y != 0)
        {
            return Error(EPhysics3DError::kInvalidArgument, "Character intent requires finite world XZ velocity and dt0.000001..1");
        }
        if (!_impl)
        {
            return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        }
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result)
        {
            return result;
        }
        auto *slot = _impl->FindCharacter(handle);
        if (!slot)
        {
            return Error(EPhysics3DError::kInvalidHandle, "Character handle is stale or belongs to another World");
        }
        if (slot->_failed)
        {
            return Error(EPhysics3DError::kInvalidState, "Character update previously failed; destroy/recreate before continuing");
        }
        const auto &desired = intent._horizontal_velocity;
        if (double(desired.x) * desired.x + double(desired.z) * desired.z > double(slot->_config._max_speed) * slot->_config._max_speed)
        {
            return Error(EPhysics3DError::kInvalidArgument, "Character desired speed exceeds configured max_speed");
        }
        try
        {
            slot->_contacts_current = false;
            auto &character = *slot->_character;
            const Impl::CharacterFilter filter(*_impl, slot->_config);
            const Impl::CharacterFilter support_filter(*_impl, slot->_config, false);
            auto &scratch = *_impl->_runtime->_scratch;
            scratch._fallback_count = 0;
            const auto errors_before = Physics3DRuntime::GetSdkErrorCount();
            // TEMP_STAIR diagnostic only: remove before final product delivery.
            const bool pending_reason = slot->_support_refresh_pending;
            const auto ground_before_refresh = character.GetGroundState();
            bool sensor_ground_reason = false;
            bool sensor_contact_reason = false;
            bool refresh_support = slot->_support_refresh_pending;
            if (!refresh_support)
            {
                // FindId compares the full owned BodyID, including its sequence; never resolve an invalid ID to an empty slot.
                const auto ground_state = character.GetGroundState();
                const auto ground_id = character.GetGroundBodyID();
                if (!ground_id.IsInvalid())
                {
                    const auto *support = _impl->FindId(ground_id);
                    if (!support)
                    {
                        slot->_failed = true;
                        return Error(EPhysics3DError::kInvalidState, "Character support body identity is no longer owned");
                    }
                    sensor_ground_reason = support->_is_trigger;
                    refresh_support = support->_is_trigger;
                }
                else if (ground_state != JPH::CharacterBase::EGroundState::InAir)
                {
                    slot->_failed = true;
                    return Error(EPhysics3DError::kInvalidState, "Character support state has no valid owned body identity");
                }
                const bool sensor_can_cancel =
                        ground_state != JPH::CharacterBase::EGroundState::OnGround && ground_state != JPH::CharacterBase::EGroundState::InAir;
                for (const auto &contact: character.GetActiveContacts())
                {
                    const auto *other = contact.mBodyB.IsInvalid() ? nullptr : _impl->FindId(contact.mBodyB);
                    if (!other)
                    {
                        slot->_failed = true;
                        return Error(EPhysics3DError::kInvalidState, "Character contact body identity is no longer owned");
                    }
                    sensor_contact_reason |= sensor_can_cancel && other->_is_trigger;
                    refresh_support |= sensor_can_cancel && other->_is_trigger;
                }
            }
            // Refresh actual edits and sensor-contaminated support, preserving WalkStairs' intentional solid OnGround transition otherwise.
            // The real ExtendedUpdate still uses the full filter and records native sensor contacts.
            if (refresh_support)
            {
                character.RefreshContacts({}, {}, support_filter, {}, scratch);
                if (character.GetMaxHitsExceeded() || scratch._fallback_count != 0)
                {
                    slot->_failed = true;
                    return Error(EPhysics3DError::kCapacity, "Character contact refresh exceeded capacity before movement");
                }
                if (Physics3DRuntime::GetSdkErrorCount() != errors_before)
                {
                    slot->_failed = true;
                    return Error(EPhysics3DError::kSdk, "SDK reported an error refreshing character support before movement");
                }
                slot->_support_refresh_pending = false;
            }
            float vertical = character.GetLinearVelocity().GetY();
            if (character.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && vertical < 0.1f)
            {
                vertical = intent._jump ? slot->_config._jump_speed : 0.0f;
            }
            vertical -= slot->_config._gravity * fixed_delta_time;
            character.SetLinearVelocity(JPH::Vec3(desired.x, vertical, desired.z));
            JPH::CharacterVirtual::ExtendedUpdateSettings settings;
            settings.mWalkStairsStepUp = JPH::Vec3(0, slot->_config._step_height, 0);
            settings.mStickToFloorStepDown = JPH::Vec3(0, -slot->_config._step_height, 0);
            // TEMP_STAIR keeps only this call's bounded pre-update values; no persistent recorder, clock or SDK mutation.
            constexpr size_t kDiagnosticContactLimit = 128;
            std::array<JPH::CharacterContact, kDiagnosticContactLimit> pre_contacts;
            const auto pre_native_count = character.GetActiveContacts().size();
            const size_t pre_count = std::min<size_t>(pre_native_count, kDiagnosticContactLimit);
            std::copy_n(character.GetActiveContacts().begin(), pre_count, pre_contacts.begin());
            const auto pre_position = character.GetPosition();
            const auto pre_rotation = character.GetRotation();
            const auto pre_ground = character.GetGroundState();
            const auto requested_velocity = character.GetLinearVelocity();
            const bool pre_can_stairs = character.CanWalkStairs(requested_velocity);
            const bool pre_truncated = pre_native_count > kDiagnosticContactLimit || character.GetMaxHitsExceeded();
            character.ExtendedUpdate(fixed_delta_time, JPH::Vec3(0, -slot->_config._gravity, 0), settings, {}, {}, filter, {}, scratch);
            slot->_last_intent = desired;
            ++slot->_updates;
            const auto &post_contacts = character.GetActiveContacts();
            const size_t post_count = std::min<size_t>(post_contacts.size(), kDiagnosticContactLimit);
            const bool post_truncated = post_contacts.size() > kDiagnosticContactLimit || character.GetMaxHitsExceeded();
            const auto opposing = [&](const JPH::CharacterContact &contact)
            {
                return contact.mHadCollision && !contact.mWasDiscarded && !contact.mIsSensorB &&
                       contact.mContactNormal.GetX() * desired.x + contact.mContactNormal.GetZ() * desired.z < -0.001f;
            };
            const bool pre_opposition = std::any_of(pre_contacts.begin(), pre_contacts.begin() + pre_count, opposing);
            const bool post_opposition = std::any_of(post_contacts.begin(), post_contacts.begin() + post_count, opposing);
            if (pre_opposition || post_opposition || pre_truncated || post_truncated)
            {
                const auto post_position = character.GetPosition();
                const auto post_rotation = character.GetRotation();
                LOG_WARNING("TEMP_STAIR_FRAME world={} entity={} updates={} pending={} sensor_checked={} sensor_ground={} sensor_contact={} refresh={} "
                            "ground_before_refresh={} "
                            "pre_opposition={} post_opposition={} pre_truncated={} post_truncated={}",
                            _impl->_token, slot->_config._user_data, slot->_updates, pending_reason, !pending_reason, sensor_ground_reason,
                            sensor_contact_reason, refresh_support, static_cast<uint32_t>(ground_before_refresh), pre_opposition, post_opposition,
                            pre_truncated, post_truncated);
                LOG_WARNING("TEMP_STAIR_STATE phase=pre world={} entity={} updates={} pos=({:.9g},{:.9g},{:.9g}) rotation=({:.9g},{:.9g},{:.9g},{:.9g}) "
                            "desired=({:.9g},{:.9g},{:.9g}) ground={} can_stairs={} native_contacts={} emitted_contacts={} truncated={}",
                            _impl->_token, slot->_config._user_data, slot->_updates, pre_position.GetX(), pre_position.GetY(), pre_position.GetZ(),
                            pre_rotation.GetX(), pre_rotation.GetY(), pre_rotation.GetZ(), pre_rotation.GetW(), requested_velocity.GetX(),
                            requested_velocity.GetY(), requested_velocity.GetZ(), static_cast<uint32_t>(pre_ground), pre_can_stairs, pre_native_count,
                            pre_count, pre_truncated);
                LOG_WARNING("TEMP_STAIR_STATE phase=post world={} entity={} updates={} pos=({:.9g},{:.9g},{:.9g}) rotation=({:.9g},{:.9g},{:.9g},{:.9g}) "
                            "desired=({:.9g},{:.9g},{:.9g}) ground={} can_stairs={} native_contacts={} emitted_contacts={} truncated={}",
                            _impl->_token, slot->_config._user_data, slot->_updates, post_position.GetX(), post_position.GetY(), post_position.GetZ(),
                            post_rotation.GetX(), post_rotation.GetY(), post_rotation.GetZ(), post_rotation.GetW(), requested_velocity.GetX(),
                            requested_velocity.GetY(), requested_velocity.GetZ(), static_cast<uint32_t>(character.GetGroundState()),
                            character.CanWalkStairs(requested_velocity), post_contacts.size(), post_count, post_truncated);
                const auto log_contact = [&](const char *phase, size_t index, const JPH::CharacterContact &contact)
                {
                    const auto *owned = contact.mBodyB.IsInvalid() ? nullptr : _impl->FindId(contact.mBodyB);
                    LOG_WARNING("TEMP_STAIR_CONTACT phase={} world={} entity={} updates={} index={} body_id={} body_valid={} owned={} owned_entity={} "
                                "contact_normal=({:.9g},{:.9g},{:.9g}) surface_normal=({:.9g},{:.9g},{:.9g}) distance={:.9g} had_collision={} discarded={} "
                                "sensor={}",
                                phase, _impl->_token, slot->_config._user_data, slot->_updates, index, contact.mBodyB.GetIndexAndSequenceNumber(),
                                !contact.mBodyB.IsInvalid(), owned != nullptr, owned ? owned->_entity : 0, contact.mContactNormal.GetX(),
                                contact.mContactNormal.GetY(), contact.mContactNormal.GetZ(), contact.mSurfaceNormal.GetX(), contact.mSurfaceNormal.GetY(),
                                contact.mSurfaceNormal.GetZ(), contact.mDistance, contact.mHadCollision, contact.mWasDiscarded, contact.mIsSensorB);
                };
                for (size_t index = 0; index < pre_count; ++index)
                {
                    log_contact("pre", index, pre_contacts[index]);
                }
                for (size_t index = 0; index < post_count; ++index)
                {
                    log_contact("post", index, post_contacts[index]);
                }
            }
            if (character.GetMaxHitsExceeded() || scratch._fallback_count != 0)
            {
                slot->_failed = true;
                return Error(EPhysics3DError::kCapacity, "Character advanced with contact/scratch overflow; do not replay this dt");
            }
            if (Physics3DRuntime::GetSdkErrorCount() != errors_before)
            {
                slot->_failed = true;
                return Error(EPhysics3DError::kSdk, "SDK reported an error while character may have advanced");
            }
            slot->_contacts_current = true;
            return {};
        }
        catch (const std::bad_alloc &)
        {
            slot->_failed = true;
            return Error(EPhysics3DError::kCapacity, "Character allocation failed; state may have advanced");
        }
    }
    Physics3DResult Physics3DWorld::TeleportCharacter(Physics3DCharacterHandle handle, const Physics3DPose &pose, bool clear_velocity)
    {
        JPH::Quat rotation;
        if (!ValidPose(pose, rotation) || std::abs(rotation.GetX()) > 1e-6f || std::abs(rotation.GetZ()) > 1e-6f)
        {
            return Error(EPhysics3DError::kInvalidArgument, "Character teleport requires finite bounded Y-up pose");
        }
        if (!_impl)
        {
            return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        }
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result)
        {
            return result;
        }
        auto *slot = _impl->FindCharacter(handle);
        if (!slot)
        {
            return Error(EPhysics3DError::kInvalidHandle, "Character handle is stale or belongs to another World");
        }
        slot->_character->SetPosition(ToSdk(pose._position));
        slot->_character->SetRotation(rotation);
        if (clear_velocity)
        {
            slot->_character->SetLinearVelocity(JPH::Vec3::sZero());
        }
        slot->_last_intent = Vector3f(0);
        slot->_contacts_current = false;
        slot->_support_refresh_pending = true;
        return {};// Contacts refresh at the next explicit update; readback must not report the old support in the meantime.
    }
    Physics3DResult Physics3DWorld::ReadCharacterSnapshot(Physics3DCharacterHandle handle, Physics3DCharacterSnapshot &snapshot) const
    {
        if (!_impl)
        {
            return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        }
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock, false);
        if (!result)
        {
            return result;
        }
        const auto *slot = _impl->FindCharacter(handle);
        if (!slot)
        {
            return Error(EPhysics3DError::kInvalidHandle, "Character handle is stale or belongs to another World");
        }
        try
        {
            const auto &character = *slot->_character;
            Physics3DCharacterSnapshot value;
            value._description = slot->_config;
            value._description._pose._position = FromSdk(character.GetPosition());
            const auto rotation = character.GetRotation();
            value._description._pose._rotation = Math::Quaternion(rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW());
            value._velocity = FromSdk(character.GetLinearVelocity());
            value._world_epoch = _impl->_token;
            value._updates = slot->_updates;
            value._contacts_available = slot->_contacts_current && !slot->_failed;
            value._contacts_truncated = character.GetMaxHitsExceeded() || slot->_failed;
            switch (character.GetGroundState())
            {
                case JPH::CharacterBase::EGroundState::OnGround:
                    value._ground_state = EPhysics3DGroundState::kOnGround;
                    break;
                case JPH::CharacterBase::EGroundState::OnSteepGround:
                    value._ground_state = EPhysics3DGroundState::kOnSteepGround;
                    break;
                case JPH::CharacterBase::EGroundState::NotSupported:
                    value._ground_state = EPhysics3DGroundState::kNotSupported;
                    break;
                case JPH::CharacterBase::EGroundState::InAir:
                    break;
            }
            if (value._ground_state != EPhysics3DGroundState::kInAir)
            {
                value._ground_normal = FromSdk(character.GetGroundNormal());
                if (const auto *support = _impl->FindId(character.GetGroundBodyID()))
                {
                    value._support_entity = support->_entity;
                }
                else
                {
                    value._contacts_available = false;
                }
            }
            for (const auto &contact: character.GetActiveContacts())
            {
                const auto *other = _impl->FindId(contact.mBodyB);
                if (!other)
                {
                    value._contacts_available = false;
                    continue;
                }
                if (contact.mIsSensorB && contact.mDistance <= 0.001f)
                {
                    if (value._trigger_entities.size() == 128)
                    {
                        value._contacts_truncated = true;
                    }
                    else
                    {
                        value._trigger_entities.push_back(other->_entity);
                    }
                }
                else if (contact.mHadCollision && !contact.mWasDiscarded && !contact.mIsSensorB)
                {
                    const auto normal = FromSdk(contact.mContactNormal);
                    value._blocked |= normal.x * slot->_last_intent.x + normal.z * slot->_last_intent.z < -0.001f;
                }
            }
            std::sort(value._trigger_entities.begin(), value._trigger_entities.end());
            value._trigger_entities.erase(std::unique(value._trigger_entities.begin(), value._trigger_entities.end()), value._trigger_entities.end());
            snapshot = std::move(value);
            return {};
        }
        catch (const std::bad_alloc &)
        {
            return Error(EPhysics3DError::kCapacity, "Character snapshot allocation failed");
        }
    }
    uint32_t Physics3DWorld::GetCharacterCount() const
    {
        if (!_impl)
        {
            return 0;
        }
        std::lock_guard lock(_impl->_runtime->_mutex);
        return static_cast<uint32_t>(
                std::count_if(_impl->_characters.begin(), _impl->_characters.end(), [](const auto &slot) { return bool(slot._character); }));
    }
    Physics3DResult Physics3DWorld::ValidateCollisionConfig(const Physics3DCollisionConfig &configuration)
    {
        for (uint32_t first = 0; first < 32; ++first)
        {
            const auto &name = configuration._names[first];
            if (name.empty() || name.size() > 64 ||
                std::any_of(name.begin(), name.end(), [](unsigned char value) { return value < 32 || value == 127; }))
            {
                return Error(EPhysics3DError::kInvalidArgument, "Layer names require unique nonempty names of at most64 bytes without control characters");
            }
            for (uint32_t second = first + 1; second < 32; ++second)
            {
                if (name == configuration._names[second])
                {
                    return Error(EPhysics3DError::kInvalidArgument, "Layer names must be unique");
                }
                if (((configuration._masks[first] >> second) & 1u) != ((configuration._masks[second] >> first) & 1u))
                {
                    return Error(EPhysics3DError::kInvalidArgument, "Layer collision matrix must be symmetric");
                }
            }
        }
        return {};
    }
    Physics3DResult Physics3DWorld::ReadLayerCollisionMasks(std::array<uint32_t, 32> &masks) const
    {
        if (!_impl)
        {
            return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        }
        std::unique_lock<std::mutex> lock;
        const auto result = _impl->Lock(lock, false);
        if (result)
        {
            masks = _impl->_pairs._matrix;
        }
        return result;
    }
    Physics3DResult Physics3DWorld::SetLayerCollisionMasks(const std::array<uint32_t, 32> &masks)
    {
        for (uint32_t first = 0; first < 32; ++first)
        {
            for (uint32_t second = first + 1; second < 32; ++second)
            {
                if (((masks[first] >> second) & 1u) != ((masks[second] >> first) & 1u))
                {
                    return Error(EPhysics3DError::kInvalidArgument, "Layer collision matrix must be symmetric");
                }
            }
        }
        if (!_impl)
        {
            return Error(EPhysics3DError::kInvalidState, "World is not initialized");
        }
        std::unique_lock<std::mutex> lock;
        auto result = _impl->Lock(lock);
        if (!result || masks == _impl->_pairs._matrix)
        {
            return result;
        }
        _impl->_pairs._matrix = masks;
        _impl->InvalidateCharacterContacts();
        auto &bodies = _impl->_world->GetBodyInterface();
        for (const auto &slot: _impl->_slots)
        {
            if (!slot._id.IsInvalid())
            {
                bodies.InvalidateContactCache(slot._id);
                if (slot._motion != EPhysics3DMotion::kStatic)
                {
                    bodies.ActivateBody(slot._id);
                }
            }
        }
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
            _impl->InvalidateCharacterContacts();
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
    uint64_t Physics3DWorld::GetEpoch() const { return _impl ? _impl->_token : 0; }
}
