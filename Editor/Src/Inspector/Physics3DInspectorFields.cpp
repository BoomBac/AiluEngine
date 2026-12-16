#include "Inspector/ComponentInspectorFields.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Scene/PrefabSystem.h"

namespace Ailu::Editor
{
    namespace
    {
        struct PhysicsPropertyState
        {
            std::any _value;
            Vector<bool> _overridden;
        };

        SceneManagement::PrefabInstance *FindPhysicsPrefab(InspectorScene &scene, ECS::Entity entity)
        {
            for (auto current = entity; scene.IsValidEntity(current);)
            {
                const auto *guid = scene.FindEntityGuid(current);
                for (auto &instance : scene.MutablePrefabInstances())
                    if (guid && instance._root_entity == *guid) return &instance;
                const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(current);
                current = hierarchy ? hierarchy->_parent : ECS::kInvalidEntity;
            }
            return nullptr;
        }

        bool IsPhysicsOverride(const SceneManagement::PrefabOverride &item, const Guid &entity, const String &component, const String &property)
        {
            return item._prefab_entity == entity && item._component == component && item._property == property;
        }

        void PersistPhysicsField(InspectorField &field, String component, Vector<String> properties)
        {
            field._commit_on_finish = true;
            const auto capture = field._capture;
            const auto restore = field._restore;
            const auto write = field._write;
            field._capture = [capture, component, properties](InspectorScene &scene, ECS::Entity entity) -> std::any
            {
                PhysicsPropertyState state{capture(scene, entity), {}};
                const auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity);
                const auto *instance = FindPhysicsPrefab(scene, entity);
                for (const auto &property : properties)
                    state._overridden.push_back(tag && instance && std::any_of(instance->_overrides.begin(), instance->_overrides.end(),
                        [&](const auto &item) { return IsPhysicsOverride(item, tag->_prefab_entity, component, property); }));
                return state;
            };
            field._write = [write, component, properties](InspectorScene &scene, ECS::Entity entity, const InspectorValue &value)
            {
                write(scene, entity, value);
                for (const auto &property : properties)
                    SceneManagement::PrefabSystem::RecordPropertyOverride(scene, entity, component, property);
            };
            field._restore = [restore, component, properties](InspectorScene &scene, ECS::Entity entity, const std::any &value)
            {
                const auto *state = std::any_cast<PhysicsPropertyState>(&value);
                if (!state) return;
                restore(scene, entity, state->_value);
                const auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity);
                auto *instance = FindPhysicsPrefab(scene, entity);
                if (!tag || !instance) return;
                for (u32 index = 0; index < properties.size(); ++index)
                    if (state->_overridden[index])
                        SceneManagement::PrefabSystem::RecordPropertyOverride(scene, entity, component, properties[index]);
                    else
                        std::erase_if(instance->_overrides, [&](const auto &item)
                            { return IsPhysicsOverride(item, tag->_prefab_entity, component, properties[index]); });
            };
        }

        void PhysicsRange(InspectorField &field, double minimum, double maximum)
        {
            field._validate = [minimum, maximum](InspectorScene &, ECS::Entity, const InspectorValue &value) -> String
            {
                double number = 0;
                if (const auto *real = std::get_if<double>(&value)) number = *real;
                else if (const auto *integer = std::get_if<i64>(&value)) number = static_cast<double>(*integer);
                else return "Expected a number";
                return std::isfinite(number) && number >= minimum && number <= maximum ? String{} :
                    std::format("Range: {:g} to {:g}", minimum, maximum);
            };
        }

        template<typename T, typename Read, typename Write>
        InspectorField PhysicsField(String key, String label, Read read, Write write, String property = {})
        {
            auto field = MakeInspectorField<T>(key, std::move(label), read, write);
            PersistPhysicsField(field, String(T::StaticTypeName()), {property.empty() ? key : property});
            return field;
        }

        String WrapPhysicsDiagnostic(String text)
        {
            // Text supports explicit lines; keep long SDK/config diagnostics inside the native property column.
            u32 column = 0;
            for (u32 index = 0; index < text.size(); ++index)
            {
                if (text[index] == '\n') column = 0;
                else if (++column >= 26 && text[index] == ' ') { text[index] = '\n'; column = 0; }
            }
            return text;
        }

        void AddPhysicsDiagnostic(Vector<InspectorField> &fields)
        {
            InspectorField field;
            field._key = "physics3d_status";
            field._label = "Physics 3D";
            field._read_only = true;
            field._persistent = false;
            field._read = [](InspectorScene &scene, ECS::Entity entity) -> std::optional<InspectorValue>
            {
                const auto *system = scene.GetRegister().GetSystem<ECS::Physics3DSystem>();
                if (!system) return String("World unavailable");
                const auto reason = system->GetDiagnostic(entity);
                if (!reason.empty()) return WrapPhysicsDiagnostic(reason);
                if (scene.GetRegister().HasComponent<ECS::CCharacterController3D>(entity))
                {
                    Physics3DCharacterSnapshot snapshot;
                    if (!system->ReadCharacterSnapshot(scene.GetRegister(), entity, snapshot))
                    {
                        return String("Character pending sync");
                    }
                    if (!snapshot._contacts_available || snapshot._contacts_truncated)
                    {
                        return String("Character contacts unavailable");
                    }
                    return String(snapshot.IsGrounded() ? "Character grounded" : "Character airborne or steep");
                }
                if (system->HasBody(entity)) return String("Body synchronized");
                return String("No body: add/enable Collider;\npending fixed sync");
            };
            fields.push_back(std::move(field));
        }
    }

    void ConfigurePhysics3DEnabledInspectorField(const ComponentEditorContext &context, InspectorField &field)
    {
        const auto type = context._component_info->_component_type;
        if (type == ECS::CRigidBody::StaticComponentTypeId())
            PersistPhysicsField(field, String(ECS::CRigidBody::StaticTypeName()), {"_enabled"});
        else if (type == ECS::CCollider::StaticComponentTypeId())
            PersistPhysicsField(field, String(ECS::CCollider::StaticTypeName()), {"_enabled"});
        else if (type == ECS::CCharacterController3D::StaticComponentTypeId())
        {
            PersistPhysicsField(field, String(ECS::CCharacterController3D::StaticTypeName()), {"_enabled"});
        }
    }

    void BuildRigidBody3DInspectorFields(const ComponentEditorContext &, Vector<InspectorField> &fields)
    {
        using T = ECS::CRigidBody;
        fields.push_back(PhysicsField<T>("_motion", "Motion", [](T &c) { return c._motion; }, [](T &c, auto v) { c._motion = v; }));
        fields.back()._choices = {"Static", "Dynamic", "Kinematic"};
        PhysicsRange(fields.back(), 0, 2);
        fields.push_back(PhysicsField<T>("_mass", "Mass (kg)", [](T &c) { return c._mass; }, [](T &c, f32 v) { c._mass = v; }));
        PhysicsRange(fields.back(), .0001, 100000000);
        fields.back()._enabled = [](InspectorScene &scene, ECS::Entity entity)
            { const auto *c = scene.GetRegister().GetComponent<T>(entity); return c && c->_motion == EPhysics3DMotion::kDynamic; };
        fields.push_back(PhysicsField<T>("_gravity_scale", "Gravity Scale", [](T &c) { return c._gravity_scale; }, [](T &c, f32 v) { c._gravity_scale = v; }));
        PhysicsRange(fields.back(), -100, 100);
        fields.push_back(PhysicsField<T>("_allow_sleeping", "Allow Sleep", [](T &c) { return c._allow_sleeping; }, [](T &c, bool v) { c._allow_sleeping = v; }));
        fields.push_back(PhysicsField<T>("_continuous", "Continuous (CCD)", [](T &c) { return c._continuous; }, [](T &c, bool v) { c._continuous = v; }));
        for (u32 axis = 0; axis < 3; ++axis)
        {
            fields.push_back(MakeReadOnlyInspectorField<T>(std::format("_velocity[{}]", axis), std::format("Velocity {} (m/s)", "XYZ"[axis]),
                [axis](T &c) { return c._velocity[axis]; }));
            fields.back()._persistent = false;
            fields.push_back(MakeReadOnlyInspectorField<T>(std::format("_angular_velocity[{}]", axis), std::format("Angular {} (rad/s)", "XYZ"[axis]),
                [axis](T &c) { return c._angular_velocity[axis]; }));
            fields.back()._persistent = false;
        }
        AddPhysicsDiagnostic(fields);
    }

    void BuildCharacterController3DInspectorFields(const ComponentEditorContext &, Vector<InspectorField> &fields)
    {
        using T = ECS::CCharacterController3D;
        fields.push_back(PhysicsField<T>("_radius", "Radius (m)", [](T &c) { return c._radius; }, [](T &c, f32 value) { c._radius = value; }));
        PhysicsRange(fields.back(), .001, 100);
        fields.push_back(PhysicsField<T>(
                "_cylinder_half_height", "Cylinder Half Height (m)", [](T &c) { return c._cylinder_half_height; },
                [](T &c, f32 value) { c._cylinder_half_height = value; }));
        PhysicsRange(fields.back(), 0, 100);
        for (u32 axis = 0; axis < 3; ++axis)
        {
            fields.push_back(PhysicsField<T>(
                    std::format("_center[{}]", axis), std::format("Center {} (m)", "XYZ"[axis]), [axis](T &c) { return c._center[axis]; },
                    [axis](T &c, f32 value) { c._center[axis] = value; }, "_center"));
            PhysicsRange(fields.back(), -10000, 10000);
        }
        fields.push_back(
                PhysicsField<T>("_step_height", "Step Height (m)", [](T &c) { return c._step_height; }, [](T &c, f32 value) { c._step_height = value; }));
        PhysicsRange(fields.back(), 0, 2);
        fields.push_back(PhysicsField<T>(
                "_max_slope_degrees", "Max Slope (degrees)", [](T &c) { return c._max_slope_degrees; }, [](T &c, f32 value) { c._max_slope_degrees = value; }));
        PhysicsRange(fields.back(), 1, 89);
        fields.push_back(PhysicsField<T>("_gravity", "Gravity (m/s2)", [](T &c) { return c._gravity; }, [](T &c, f32 value) { c._gravity = value; }));
        PhysicsRange(fields.back(), 0, 1000);
        fields.push_back(PhysicsField<T>("_max_speed", "Max Speed (m/s)", [](T &c) { return c._max_speed; }, [](T &c, f32 value) { c._max_speed = value; }));
        PhysicsRange(fields.back(), 0, 50);
        fields.push_back(
                PhysicsField<T>("_jump_speed", "Jump Speed (m/s)", [](T &c) { return c._jump_speed; }, [](T &c, f32 value) { c._jump_speed = value; }));
        PhysicsRange(fields.back(), 0, 50);
        fields.push_back(PhysicsField<T>("_layer", "Layer (0-31)", [](T &c) { return c._layer; }, [](T &c, u32 value) { c._layer = value; }));
        PhysicsRange(fields.back(), 0, 31);
        fields.push_back(PhysicsField<T>("_mask", "Mask (decimal)", [](T &c) { return c._mask; }, [](T &c, u32 value) { c._mask = value; }));
        PhysicsRange(fields.back(), 0, 4294967295.0);
        for (const bool grounded: {true, false})
        {
            InspectorField field;
            field._key = grounded ? "character_grounded" : "character_blocked";
            field._label = grounded ? "Grounded" : "Blocked";
            field._read_only = true;
            field._persistent = false;
            field._read = [grounded](InspectorScene &scene, ECS::Entity entity) -> std::optional<InspectorValue>
            {
                const auto *system = scene.GetRegister().GetSystem<ECS::Physics3DSystem>();
                Physics3DCharacterSnapshot snapshot;
                if (!system || !system->ReadCharacterSnapshot(scene.GetRegister(), entity, snapshot) || !snapshot._contacts_available ||
                    snapshot._contacts_truncated)
                {
                    return std::nullopt;
                }
                return grounded ? snapshot.IsGrounded() : snapshot._blocked;
            };
            fields.push_back(std::move(field));
        }
        for (u32 axis = 0; axis < 3; ++axis)
        {
            InspectorField field;
            field._key = std::format("character_velocity[{}]", axis);
            field._label = std::format("Velocity {} (m/s)", "XYZ"[axis]);
            field._read_only = true;
            field._persistent = false;
            field._read = [axis](InspectorScene &scene, ECS::Entity entity) -> std::optional<InspectorValue>
            {
                const auto *system = scene.GetRegister().GetSystem<ECS::Physics3DSystem>();
                Physics3DCharacterSnapshot snapshot;
                if (!system || !system->ReadCharacterSnapshot(scene.GetRegister(), entity, snapshot))
                {
                    return std::nullopt;
                }
                return snapshot._velocity[axis];
            };
            fields.push_back(std::move(field));
        }
        AddPhysicsDiagnostic(fields);
    }

    void BuildCollider3DInspectorFields(const ComponentEditorContext &, Vector<InspectorField> &fields)
    {
        using T = ECS::CCollider;
        auto shape = MakeInspectorField<T>("_type", "Shape", [](T &c) { return c._type; }, [](T &c, ECS::EColliderType v)
        {
            c._type = v;
            // Shape changes publish valid dimensions, including an integral local capsule axis.
            if (v == ECS::EColliderType::kCapsule) c._param = {.5f, 1.f, 1.f};
            else if (v == ECS::EColliderType::kSphere) c._param = {.5f, 0.f, 0.f};
            else c._param = Vector3f(.5f);
        });
        SetInspectorSnapshot<T>(shape, [](T &c) { return std::pair(c._type, c._param); },
            [](T &c, const auto &state) { c._type = state.first; c._param = state.second; });
        PersistPhysicsField(shape, String(T::StaticTypeName()), {"_type", "_param"});
        shape._choices = {"Box", "Sphere", "Capsule"};
        shape._rebuild = true;
        PhysicsRange(shape, 0, 2);
        fields.push_back(std::move(shape));
        fields.push_back(PhysicsField<T>("_is_trigger", "Is Trigger", [](T &c) { return c._is_trigger; }, [](T &c, bool v) { c._is_trigger = v; }));
        for (u32 axis = 0; axis < 3; ++axis)
        {
            fields.push_back(PhysicsField<T>(std::format("_center[{}]", axis), std::format("Center {} (m)", "XYZ"[axis]),
                [axis](T &c) { return c._center[axis]; }, [axis](T &c, f32 v) { c._center[axis] = v; }, "_center"));
            PhysicsRange(fields.back(), -10000, 10000);
        }
        const auto conditioned = [&fields](auto condition)
        {
            const auto read = fields.back()._read;
            fields.back()._read = [read, condition](InspectorScene &scene, ECS::Entity entity) -> std::optional<InspectorValue>
            {
                const auto *c = scene.GetRegister().GetComponent<T>(entity);
                return c && condition(*c) ? read(scene, entity) : std::nullopt;
            };
        };
        for (u32 axis = 0; axis < 3; ++axis)
        {
            fields.push_back(PhysicsField<T>(std::format("size:{}", axis), std::format("Half Extents {} (m)", "XYZ"[axis]),
                [axis](T &c) { return c._param[axis]; }, [axis](T &c, f32 v) { c._param[axis] = v; }, "_param"));
            PhysicsRange(fields.back(), .0001, 10000);
            conditioned([](const T &c) { return c._type == ECS::EColliderType::kBox; });
        }
        fields.push_back(PhysicsField<T>("radius", "Radius (m)", [](T &c) { return c._param.x; }, [](T &c, f32 v) { c._param.x = v; }, "_param"));
        PhysicsRange(fields.back(), .0001, 10000);
        conditioned([](const T &c) { return c._type != ECS::EColliderType::kBox; });
        fields.push_back(PhysicsField<T>("height", "Cylinder Height (m)", [](T &c) { return c._param.y; }, [](T &c, f32 v) { c._param.y = v; }, "_param"));
        PhysicsRange(fields.back(), 0, 20000);
        conditioned([](const T &c) { return c._type == ECS::EColliderType::kCapsule; });
        fields.push_back(PhysicsField<T>("axis", "Capsule Axis", [](T &c) { return static_cast<i32>(c._param.z); },
            [](T &c, i32 v) { c._param.z = static_cast<f32>(v); }, "_param"));
        fields.back()._choices = {"X", "Y", "Z"};
        PhysicsRange(fields.back(), 0, 2);
        conditioned([](const T &c) { return c._type == ECS::EColliderType::kCapsule; });
        fields.push_back(PhysicsField<T>("_friction", "Friction", [](T &c) { return c._friction; }, [](T &c, f32 v) { c._friction = v; }));
        PhysicsRange(fields.back(), 0, 10);
        fields.push_back(PhysicsField<T>("_restitution", "Restitution", [](T &c) { return c._restitution; }, [](T &c, f32 v) { c._restitution = v; }));
        PhysicsRange(fields.back(), 0, 1);
        fields.push_back(PhysicsField<T>("_layer", "Layer (0-31)", [](T &c) { return c._layer; }, [](T &c, u32 v) { c._layer = v; }));
        PhysicsRange(fields.back(), 0, 31);
        fields.push_back(PhysicsField<T>("_mask", "Mask (decimal)", [](T &c) { return c._mask; }, [](T &c, u32 v) { c._mask = v; }));
        PhysicsRange(fields.back(), 0, 4294967295.0);
        AddPhysicsDiagnostic(fields);
    }
}
