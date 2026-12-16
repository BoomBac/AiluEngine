#include "Physics/2D/Physics2DComponents.h"
#include "Physics/3D/Physics3DCharacterTypes.h"
#include "Automation/AutomationPhysicsService.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationTransaction.h"
#include "Physics/2D/Physics2DSystem.h"
#include "Physics/3D/Physics3DAuthoring.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <set>

namespace Ailu::Editor
{
    namespace
    {
        using namespace ECS;
        using namespace SceneManagement;
        constexpr size_t kMaxEntities = 128;

        bool Fields(const AutomationObject &arguments, std::initializer_list<StringView> allowed)
        {
            return std::all_of(arguments.begin(), arguments.end(),
                               [&](const auto &entry) { return std::find(allowed.begin(), allowed.end(), entry.first) != allowed.end(); });
        }

        bool EntityGuids(const AutomationObject &arguments, Vector<Guid> &guids)
        {
            const auto it = arguments.find("entity_guids");
            if (it == arguments.end() || !it->second.IsArray() || it->second.AsArray().empty() || it->second.AsArray().size() > kMaxEntities)
                return false;
            std::set<String> unique;
            for (const auto &value: it->second.AsArray())
            {
                if (!value.IsString())
                    return false;
                const auto text = value.AsString();
                if (text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-')
                    return false;
                for (size_t index = 0; index < text.size(); ++index)
                {
                    if (index == 8 || index == 13 || index == 18 || index == 23)
                        continue;
                    const char value_char = text[index];
                    if (!((value_char >= '0' && value_char <= '9') || (value_char >= 'a' && value_char <= 'f') || (value_char >= 'A' && value_char <= 'F')))
                        return false;
                }
                Guid guid(text);
                if (!guid.IsValid() || !unique.insert(guid.ToString()).second)
                    return false;
                guids.push_back(guid);
            }
            return true;
        }

        bool Number(const AutomationValue &value, double minimum, double maximum, float &out)
        {
            if (!value.IsNumber())
                return false;
            const double number = value.AsFloat();
            if (!std::isfinite(number) || number < minimum || number > maximum)
                return false;
            out = static_cast<float>(number);
            return std::isfinite(out);
        }

        bool VectorValue(const AutomationValue &value, Vector3f &out)
        {
            if (!value.IsArray() || value.AsArray().size() != 3)
                return false;
            const auto &array = value.AsArray();
            return Number(array[0], -1e30, 1e30, out.x) && Number(array[1], -1e30, 1e30, out.y) && Number(array[2], -1e30, 1e30, out.z);
        }

        const char *PhysicsErrorName(EPhysics3DError error)
        {
            switch (error)
            {
                case EPhysics3DError::kInvalidArgument:
                    return "invalid_argument";
                case EPhysics3DError::kInvalidHandle:
                    return "invalid_handle";
                case EPhysics3DError::kInvalidState:
                    return "invalid_state";
                case EPhysics3DError::kBusy:
                    return "busy";
                case EPhysics3DError::kCapacity:
                    return "capacity";
                case EPhysics3DError::kSdk:
                    return "sdk";
                default:
                    return "none";
            }
        }
        String MotionName(EPhysics3DMotion motion)
        {
            switch (motion)
            {
                case EPhysics3DMotion::kStatic:
                    return "kStatic";
                case EPhysics3DMotion::kDynamic:
                    return "kDynamic";
                case EPhysics3DMotion::kKinematic:
                    return "kKinematic";
                default:
                    return "invalid";
            }
        }

        String ShapeName(EColliderType shape)
        {
            switch (shape)
            {
                case EColliderType::kBox:
                    return "kBox";
                case EColliderType::kSphere:
                    return "kSphere";
                case EColliderType::kCapsule:
                    return "kCapsule";
                default:
                    return "invalid";
            }
        }

        AutomationValue ColliderValue(const CCollider &collider)
        {
            return AutomationValue(AutomationObject{{"_type", AutomationValue(ShapeName(collider._type))},
                                                    {"_center", ToAutomationValue(collider._center)},
                                                    {"_param", ToAutomationValue(collider._param)},
                                                    {"_is_trigger", AutomationValue(collider._is_trigger)},
                                                    {"_friction", AutomationValue(collider._friction)},
                                                    {"_restitution", AutomationValue(collider._restitution)},
                                                    {"_layer", AutomationValue(collider._layer)},
                                                    {"_mask", AutomationValue(collider._mask)}});
        }

        AutomationValue Diagnostic(const Guid &guid, const String &code, const String &path, const String &message, const String &suggestion,
                                   const char *severity = "error")
        {
            return AutomationValue(AutomationObject{{"code", AutomationValue(code)},
                                                    {"severity", AutomationValue(severity)},
                                                    {"target", AutomationValue(guid.ToString())},
                                                    {"property_path", AutomationValue(path)},
                                                    {"message", AutomationValue(message)},
                                                    {"suggestion", AutomationValue(suggestion)}});
        }

        template<typename T, typename Read, typename Write>
        void Field(ComponentDescriptor &descriptor, const char *path, EAutomationValueType type, Read reader, Write writer, Vector<String> enum_values = {})
        {
            descriptor._fields.push_back({path, path, type, "Physics3D", std::move(enum_values), true});
            descriptor._readers.emplace(path, [reader](const void *instance) { return reader(*static_cast<const T *>(instance)); });
            descriptor._writers.emplace(path,
                                        [writer](void *instance, const AutomationValue &value)
                                        {
                                            T candidate = *static_cast<T *>(instance);
                                            if (!writer(candidate, value))
                                                return false;
                                            *static_cast<T *>(instance) = candidate;
                                            return true;
                                        });
        }

        template<typename T>
        void FloatField(ComponentDescriptor &descriptor, const char *path, float T::*member, float minimum, float maximum)
        {
            Field<T>(
                    descriptor, path, EAutomationValueType::kFloat, [member](const T &value) { return AutomationValue(value.*member); },
                    [=](T &component, const AutomationValue &value) { return Number(value, minimum, maximum, component.*member); });
        }

        template<typename T>
        void BoolField(ComponentDescriptor &descriptor, const char *path, bool T::*member)
        {
            Field<T>(
                    descriptor, path, EAutomationValueType::kBool, [member](const T &value) { return AutomationValue(value.*member); },
                    [member](T &component, const AutomationValue &value)
                    {
                        if (!value.IsBool())
                            return false;
                        component.*member = value.AsBool();
                        return true;
                    });
        }

        void RegisterDescriptors()
        {
            auto &registry = ComponentDescriptorRegistry::Get();
            if (!registry.Find("Ailu.ECS.CRigidBody"))
            {
                ComponentDescriptor body;
                body._stable_type = "Ailu.ECS.CRigidBody";
                body._display_name = "Rigid Body 3D";
                // Cross-field motion/mass/CCD validation belongs at the final transaction boundary, not each scalar write.
                FloatField(body, "_mass", &CRigidBody::_mass, 0, 1e8f);
                FloatField(body, "_gravity_scale", &CRigidBody::_gravity_scale, -100, 100);
                BoolField(body, "_allow_sleeping", &CRigidBody::_allow_sleeping);
                BoolField(body, "_continuous", &CRigidBody::_continuous);
                Field<CRigidBody>(
                        body, "_motion", EAutomationValueType::kEnum, [](const CRigidBody &value) { return AutomationValue(MotionName(value._motion)); },
                        [](CRigidBody &component, const AutomationValue &value)
                        {
                            if (!value.IsString())
                                return false;
                            const String name = value.AsString();
                            if (name == "kStatic")
                                component._motion = EPhysics3DMotion::kStatic;
                            else if (name == "kDynamic")
                                component._motion = EPhysics3DMotion::kDynamic;
                            else if (name == "kKinematic")
                                component._motion = EPhysics3DMotion::kKinematic;
                            else
                                return false;
                            return true;
                        },
                        {"kStatic", "kDynamic", "kKinematic"});
                registry.Register(std::move(body));
            }
            if (!registry.Find("Ailu.ECS.CCharacterController3D"))
            {
                ComponentDescriptor character;
                character._stable_type = "Ailu.ECS.CCharacterController3D";
                character._display_name = "Character Controller 3D";
                FloatField(character, "_radius", &CCharacterController3D::_radius, 0.001f, 100);
                FloatField(character, "_cylinder_half_height", &CCharacterController3D::_cylinder_half_height, 0, 100);
                FloatField(character, "_step_height", &CCharacterController3D::_step_height, 0, 2);
                FloatField(character, "_max_slope_degrees", &CCharacterController3D::_max_slope_degrees, 1, 89);
                FloatField(character, "_gravity", &CCharacterController3D::_gravity, 0, 1000);
                FloatField(character, "_max_speed", &CCharacterController3D::_max_speed, 0, 50);
                FloatField(character, "_jump_speed", &CCharacterController3D::_jump_speed, 0, 50);
                Field<CCharacterController3D>(
                        character, "_center", EAutomationValueType::kVector,
                        [](const CCharacterController3D &value) { return ToAutomationValue(value._center); },
                        [](CCharacterController3D &component, const AutomationValue &value) { return VectorValue(value, component._center); });
                for (const auto &[path, member]: {std::pair{"_layer", &CCharacterController3D::_layer}, std::pair{"_mask", &CCharacterController3D::_mask}})
                {
                    Field<CCharacterController3D>(
                            character, path, EAutomationValueType::kInteger,
                            [member](const CCharacterController3D &value) { return AutomationValue(value.*member); },
                            [member](CCharacterController3D &component, const AutomationValue &value)
                            {
                                if (!value.IsInt() || value.AsInt(-1) < 0 || value.AsUInt() > (member == &CCharacterController3D::_layer ? 31u : 0xffffffffu))
                                {
                                    return false;
                                }
                                component.*member = static_cast<u32>(value.AsUInt());
                                return true;
                            });
                }
                registry.Register(std::move(character));
            }
            if (!registry.Find("Ailu.ECS.CCollider"))
            {
                ComponentDescriptor collider;
                collider._stable_type = "Ailu.ECS.CCollider";
                collider._display_name = "Collider 3D";
                FloatField(collider, "_friction", &CCollider::_friction, 0, 10);
                FloatField(collider, "_restitution", &CCollider::_restitution, 0, 1);
                BoolField(collider, "_is_trigger", &CCollider::_is_trigger);
                for (const auto &[path, member]: {std::pair{"_center", &CCollider::_center}, std::pair{"_param", &CCollider::_param}})
                {
                    Field<CCollider>(
                            collider, path, EAutomationValueType::kVector, [member](const CCollider &value) { return ToAutomationValue(value.*member); },
                            [member](CCollider &component, const AutomationValue &value) { return VectorValue(value, component.*member); });
                }
                for (const auto &[path, member]: {std::pair{"_layer", &CCollider::_layer}, std::pair{"_mask", &CCollider::_mask}})
                {
                    Field<CCollider>(
                            collider, path, EAutomationValueType::kInteger, [member](const CCollider &value) { return AutomationValue(value.*member); },
                            [member](CCollider &component, const AutomationValue &value)
                            {
                                if (!value.IsInt() || value.AsInt(-1) < 0 || value.AsUInt() > (member == &CCollider::_layer ? 31u : 0xffffffffu))
                                    return false;
                                component.*member = static_cast<u32>(value.AsUInt());
                                return true;
                            });
                }
                Field<CCollider>(
                        collider, "_type", EAutomationValueType::kEnum, [](const CCollider &value) { return AutomationValue(ShapeName(value._type)); },
                        [](CCollider &component, const AutomationValue &value)
                        {
                            if (!value.IsString())
                                return false;
                            const String name = value.AsString();
                            if (name == "kBox")
                                component._type = EColliderType::kBox;
                            else if (name == "kSphere")
                                component._type = EColliderType::kSphere;
                            else if (name == "kCapsule")
                                component._type = EColliderType::kCapsule;
                            else
                                return false;
                            return true;
                        },
                        {"kBox", "kSphere", "kCapsule"});
                registry.Register(std::move(collider));
            }
        }

        void Operation(AutomationArray &operations, const char *operation, AutomationObject arguments)
        {
            operations.emplace_back(
                    AutomationValue(AutomationObject{{"operation", AutomationValue(operation)}, {"arguments", AutomationValue(std::move(arguments))}}));
        }

        void SetField(AutomationArray &operations, const String &guid, const char *type, const char *path, AutomationValue value)
        {
            AutomationObject target{{"kind", AutomationValue("component")}, {"entity_guid", AutomationValue(guid)}, {"component_type", AutomationValue(type)}};
            Operation(operations, "scene.set_property",
                      {{"target", AutomationValue(std::move(target))}, {"property_path", AutomationValue(path)}, {"value", std::move(value)}});
        }
    }// namespace

    bool AutomationPhysicsService::AffectsPhysics(StringView component_type)
    {
        return component_type == "Ailu.ECS.CRigidBody" || component_type == "Ailu.ECS.CCollider" || component_type == "Ailu.ECS.TransformComponent" ||
               component_type == "Ailu.ECS.CHierarchy" || component_type == "Ailu.ECS.CCharacterController3D" ||
               component_type == "Ailu.ECS.RigidBody2DComponent" || component_type == "Ailu.ECS.Collider2DComponent";
    }

    AutomationResult AutomationPhysicsService::ValidateEntity(Scene &scene, u64 entity)
    {
        auto &registry = scene.GetRegister();
        const auto validate = [&](Entity target) -> AutomationResult
        {
            const auto *rigid = registry.GetComponent<CRigidBody>(target);
            const auto *collider = registry.GetComponent<CCollider>(target);
            Physics3DResult result;
            Physics3DConfigurationDiagnostic diagnostic;
            if (rigid)
            {
                SceneRigidBodyComponentDocument document;
                document.CaptureFrom(*rigid);
                CRigidBody checked;
                result = document.ApplyTo(checked);
                diagnostic = {"invalid_rigidbody", "CRigidBody", "Correct motion/mass/gravity configuration."};
            }
            if (result && collider)
            {
                SceneColliderComponentDocument document;
                document.CaptureFrom(*collider);
                CCollider checked;
                result = document.ApplyTo(checked);
                diagnostic = {"invalid_collider", "CCollider", "Correct local shape/material/layer configuration."};
            }
            const auto *character = registry.GetComponent<CCharacterController3D>(target);
            if (result && character)
            {
                SceneCharacterController3DComponentDocument document;
                document.CaptureFrom(*character);
                CCharacterController3D checked;
                result = document.ApplyTo(checked);
                diagnostic = {"invalid_character", "CCharacterController3D", "Correct capsule/movement/layer configuration."};
            }
            if (result && collider)
            {
                Physics3DBodyDesc description;
                result = Physics3DAuthoring::Describe(registry, target, scene.SceneRoot(), description, diagnostic);
                if (!result && diagnostic._code == "disabled")
                {
                    result = {};// Disabled ordinary metadata may coexist with an active character.
                }
            }
            if (result && character)
            {
                Physics3DCharacterDesc description;
                result = Physics3DAuthoring::DescribeCharacter(registry, target, scene.SceneRoot(), description, diagnostic);
                if (!result && diagnostic._code == "disabled")
                {
                    result = {};
                }
            }
            if (result)
                return AutomationResult::Ok(AutomationValue{});
            auto error = AutomationError::Make(AutomationErrors::kInvalidArgument, result._message);
            error._details.emplace("diagnostics",
                                   AutomationValue(AutomationArray{Diagnostic(scene.GetEntityGuid(target), diagnostic._code, diagnostic._property_path,
                                                                              result._message, diagnostic._suggestion)}));
            return AutomationResult::Fail(std::move(error));
        };
        if (!registry.IsAlive(entity))
            return AutomationResult::Ok(AutomationValue{});
        auto result = validate(entity);
        if (!result._success)
            return result;
        // A Transform/hierarchy edit may invalidate descendant bodies, including direct children of the Scene root.
        for (Entity child: registry.EntityView<CCollider>())
        {
            if (child != entity && scene.IsDescendantOf(child, entity))
            {
                result = validate(child);
                if (!result._success)
                    return result;
            }
        }
        for (const Entity child: scene.EntityView())
        {
            if (child != entity && registry.HasComponent<CCharacterController3D>(child) && scene.IsDescendantOf(child, entity))
            {
                result = validate(child);
                if (!result._success)
                {
                    return result;
                }
            }
        }
        return AutomationResult::Ok(AutomationValue{});
    }

    AutomationResult AutomationPhysicsService::ValidateTransaction(Scene &scene, const AutomationTransaction &transaction,
                                                                   const HashMap<String, AutomationValue> &temporary_results)
    {
        std::set<Guid> targets;
        for (const auto &operation: transaction._operations)
        {
            const auto arguments = ResolveTransactionTempRefs(operation._arguments, temporary_results);
            if (operation._operation == "scene.set_property")
            {
                const auto target_it = arguments.find("target");
                if (target_it != arguments.end() && target_it->second.IsObject())
                {
                    const auto target = ParseTarget(target_it->second.AsObject());
                    if (target._kind == EAutomationTargetKind::kComponent && AffectsPhysics(target._component_type))
                        targets.insert(target._entity_guid);
                }
            }
            else if (operation._operation == "scene.reparent_entity" ||
                     ((operation._operation == "scene.add_component" || operation._operation == "scene.remove_component") &&
                      arguments.contains("component_type") && AffectsPhysics(arguments.at("component_type").AsString())))
            {
                if (arguments.contains("entity_guid"))
                    targets.insert(Guid(arguments.at("entity_guid").AsString()));
            }
        }
        for (const auto &guid: targets)
        {
            const auto result = ValidateEntity(scene, scene.FindEntity(guid));
            if (!result._success)
                return result;
        }
        return AutomationResult::Ok(AutomationValue{});
    }

    void AutomationPhysicsService::Register(EditorAutomationRegistry &registry)
    {
        RegisterDescriptors();
        for (const char *name: {"physics.inspect_layers", "physics.preview_layers", "physics.apply_layers"})
        {
            const String method(name);
            const bool inspect = method == "physics.inspect_layers";
            const bool apply = method == "physics.apply_layers";
            AutomationMethodDesc description;
            description._name = method;
            description._description = "Inspect/preview Scene-authored named3D layers or apply through one standard Undo transaction.";
            description._permission = apply ? EAutomationPermission::kSafeWrite : EAutomationPermission::kReadOnly;
            description._run_mode = EAutomationRunMode::kEdit;
            description._input_schema.AddParam("scene_guid", "Exact active authored Scene identity.", EAutomationValueType::kGuid, true);
            description._input_schema.AddParam("pair_entity_guids", "Optional two distinct configured3D entities for candidate pair rejection reasons.",
                                               EAutomationValueType::kArray);
            if (!inspect)
            {
                description._input_schema.AddParam("expected_scene_revision", "Current authored Scene edit revision.", EAutomationValueType::kInteger, true);
                description._input_schema.AddParam("names", "Exactly32 unique nonempty UTF8 names, maximum64 bytes each.", EAutomationValueType::kArray, true);
                description._input_schema.AddParam("masks", "Exactly32 u32 masks; symmetric matrix, no implicit symmetrization.", EAutomationValueType::kArray,
                                                   true);
            }
            registry.Register(method, std::move(description),
                              [inspect, apply](EditorAutomationContext &context, const AutomationObject &arguments)
                              {
                                  return Layers(context, arguments, inspect ? "inspect" : apply ? "apply" : "preview");
                              });
        }
        for (const char *name: {"physics.inspect", "physics.validate", "physics.fit_collider", "physics.apply_collider_fit"})
        {
            const String method(name);
            const bool fit = method == "physics.fit_collider" || method == "physics.apply_collider_fit";
            const bool apply = method == "physics.apply_collider_fit";
            AutomationMethodDesc desc;
            desc._name = method;
            desc._description = fit ? "Fit real mesh local bounds; preview is read-only, apply rechecks revision and uses an Undo transaction."
                                    : "Inspect authored 3D physics and applied availability without synchronizing or creating bodies.";
            desc._permission = apply ? EAutomationPermission::kSafeWrite : EAutomationPermission::kReadOnly;
            desc._run_mode = EAutomationRunMode::kEdit;
            desc._input_schema.AddParam("entity_guids", "Explicit unique entity GUIDs (1..128).", EAutomationValueType::kArray, true);
            if (fit)
            {
                desc._input_schema.AddParam("shape", "box/sphere/capsule", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("motion", "static/dynamic/kinematic (explicit intent)", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("padding", "Nonnegative local metres.", EAutomationValueType::kFloat);
                desc._input_schema.AddParam("axis", "-1=longest, 0=X, 1=Y, 2=Z.", EAutomationValueType::kInteger);
                desc._input_schema.AddParam("overwrite", "Default false: skip existing Collider.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("is_trigger", "Explicit sensor intent; default false.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("scene_guid", "Apply requires the previewed scene asset identity.", EAutomationValueType::kString, apply);
                desc._input_schema.AddParam("expected_scene_revision", "Apply requires the previewed scene revision.", EAutomationValueType::kInteger, apply);
            }
            registry.Register(method, std::move(desc), [fit, apply](EditorAutomationContext &context, const AutomationObject &arguments)
                              { return fit ? Fit(context, arguments, apply) : Inspect(context, arguments); });
        }
    }

    AutomationResult AutomationPhysicsService::Layers(EditorAutomationContext &context, const AutomationObject &arguments, StringView action)
    {
        if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
        {
            return AutomationResult::Fail(AutomationErrors::kGameplayBusy, "Authored layer configuration requires Edit mode");
        }
        const bool inspect = action == "inspect";
        if (!Fields(arguments, {"scene_guid", "expected_scene_revision", "names", "masks", "pair_entity_guids"}) || !arguments.contains("scene_guid") ||
            (inspect && (arguments.contains("expected_scene_revision") || arguments.contains("names") || arguments.contains("masks"))))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Layer arguments do not match this operation");
        }
        Vector<Guid> scene_ids;
        if (!EntityGuids({{"entity_guids", AutomationValue(AutomationArray{arguments.at("scene_guid")})}}, scene_ids))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Layer configuration requires a valid scene_guid");
        }
        auto *scene = SceneMgr::Get().ActiveScene();
        if (!scene || scene->AssetGuid() != scene_ids.front())
        {
            return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Active Scene identity does not match");
        }
        auto configuration = scene->GetPhysics3DCollisionConfig();
        if (!inspect)
        {
            const auto revision = arguments.find("expected_scene_revision"), names = arguments.find("names"), masks = arguments.find("masks");
            if (revision == arguments.end() || !revision->second.IsInt() || revision->second.AsInt(-1) < 0 || names == arguments.end() ||
                !names->second.IsArray() || names->second.AsArray().size() != 32 || masks == arguments.end() || !masks->second.IsArray() ||
                masks->second.AsArray().size() != 32)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Layer edit requires revision and exactly32 names/masks");
            }
            if (revision->second.AsUInt() != scene->EditRevision())
            {
                return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Authored Scene revision changed");
            }
            for (u32 index = 0; index < 32; ++index)
            {
                const auto &name = names->second.AsArray()[index], &mask = masks->second.AsArray()[index];
                if (!name.IsString() || !mask.IsInt() || mask.AsInt(-1) < 0 || mask.AsUInt() > 0xffffffffu)
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Layer names must be strings and masks exactu32");
                }
                configuration._names[index] = name.AsString();
                configuration._masks[index] = static_cast<u32>(mask.AsUInt());
            }
        }
        const auto validated = Physics3DWorld::ValidateCollisionConfig(configuration);
        if (!validated)
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, validated._message);
        }
        AutomationObject pair;
        if (const auto it = arguments.find("pair_entity_guids"); it != arguments.end())
        {
            Vector<Guid> ids;
            if (!EntityGuids({{"entity_guids", it->second}}, ids) || ids.size() != 2)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Pair preview requires two distinct valid GUIDs");
            }
            struct Profile
            {
                u32 _layer = 0;
                u32 _mask = ~0u;
                bool _character = false;
                bool _dynamic = false;
                bool _trigger = false;
            };
            Profile profiles[2];
            for (u32 index = 0; index < 2; ++index)
            {
                const Entity entity = scene->FindEntity(ids[index]);
                auto &profile = profiles[index];
                Physics3DConfigurationDiagnostic diagnostic;
                Physics3DResult result;
                if (scene->GetRegister().IsComponentEnabled<CCharacterController3D>(entity))
                {
                    Physics3DCharacterDesc description;
                    result = Physics3DAuthoring::DescribeCharacter(scene->GetRegister(), entity, scene->SceneRoot(), description, diagnostic);
                    profile._layer = description._layer;
                    profile._mask = description._mask;
                    profile._character = true;
                }
                else
                {
                    Physics3DBodyDesc description;
                    result = Physics3DAuthoring::Describe(scene->GetRegister(), entity, scene->SceneRoot(), description, diagnostic);
                    profile._layer = description._layer;
                    profile._mask = description._mask;
                    profile._dynamic = description._motion == EPhysics3DMotion::kDynamic;
                    profile._trigger = description._is_trigger;
                }
                if (!result || scene->IsEntityPendingDelete(entity))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Pair target has no currently valid3D configuration: " + result._message);
                }
            }
            const auto &first = profiles[0], &second = profiles[1];
            AutomationArray reasons;
            if (!(configuration._masks[first._layer] & (1u << second._layer)))
            {
                reasons.emplace_back("layer_matrix");
            }
            if (!(first._mask & (1u << second._layer)))
            {
                reasons.emplace_back("first_mask");
            }
            if (!(second._mask & (1u << first._layer)))
            {
                reasons.emplace_back("second_mask");
            }
            if (first._character && second._character)
            {
                reasons.emplace_back("unsupported_character_pair");
            }
            else if (!first._character && !second._character && !first._dynamic && !second._dynamic)
            {
                reasons.emplace_back("motion_pair");
            }
            const bool allowed = reasons.empty();
            pair = {{"source", AutomationValue("authored_candidate")},
                    {"allowed", AutomationValue(allowed)},
                    {"response", AutomationValue(!allowed                            ? "none"
                                                 : first._trigger || second._trigger ? "trigger"
                                                                                     : "solid")},
                    {"reasons", AutomationValue(std::move(reasons))}};
        }
        AutomationArray names, masks;
        for (u32 index = 0; index < 32; ++index)
        {
            names.emplace_back(configuration._names[index]);
            masks.emplace_back(configuration._masks[index]);
        }
        const auto &authored = scene->GetPhysics3DCollisionConfig();
        const bool changed = configuration._names != authored._names || configuration._masks != authored._masks;
        AutomationArray operations;
        if (changed)
        {
            Operation(operations, "scene.set_physics3d_collision_config",
                      {{"scene_guid", AutomationValue(scene->AssetGuid().ToString())}, {"names", AutomationValue(names)}, {"masks", AutomationValue(masks)}});
        }
        AutomationObject transaction{{"label", AutomationValue("Configure3D collision layers")},
                                     {"expected_scene_revision", AutomationValue(scene->EditRevision())},
                                     {"operations", AutomationValue(std::move(operations))}};
        if (action == "apply")
        {
            if (!changed)
            {
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"applied", AutomationValue(false)}, {"reason", AutomationValue("unchanged")}}));
            }
            if (!context._registry)
            {
                return AutomationResult::Fail(AutomationErrors::kInternalError, "Missing owning Automation registry");
            }
            return context._registry->Invoke("editor.apply_transaction", context, transaction);
        }
        return AutomationResult::Ok(AutomationValue(AutomationObject{{"source", AutomationValue("authored")},
                                                                     {"valid", AutomationValue(true)},
                                                                     {"scene_guid", AutomationValue(scene->AssetGuid().ToString())},
                                                                     {"scene_revision", AutomationValue(scene->EditRevision())},
                                                                     {"names", AutomationValue(std::move(names))},
                                                                     {"masks", AutomationValue(std::move(masks))},
                                                                     {"pair", AutomationValue(std::move(pair))},
                                                                     {"transaction", AutomationValue(std::move(transaction))}}));
    }

    AutomationResult AutomationPhysicsService::Inspect(EditorAutomationContext &, const AutomationObject &arguments)
    {
        if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
            return AutomationResult::Fail(AutomationErrors::kGameplayBusy, "M1 authoring requires Edit mode; stop Play/Simulate first");
        Vector<Guid> guids;
        if (!Fields(arguments, {"entity_guids"}) || !EntityGuids(arguments, guids))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Expected unique valid entity_guids (1..128), with no unknown fields");
        Scene *scene = SceneMgr::Get().ActiveScene();
        if (!scene)
            return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "No active scene");
        auto &registry = scene->GetRegister();
        const auto *physics = registry.GetSystem<Physics3DSystem>();
        AutomationArray bodies;
        for (const Guid &guid: guids)
        {
            const Entity entity = scene->FindEntity(guid);
            Physics3DBodyDesc description;
            Physics3DConfigurationDiagnostic diagnostic;
            const auto result = Physics3DAuthoring::Describe(registry, entity, scene->SceneRoot(), description, diagnostic);
            const bool created = physics && physics->HasBody(entity);
            AutomationObject body{{"entity_guid", AutomationValue(guid.ToString())},
                                  {"configured", AutomationValue(bool(result))},
                                  {"body_created", AutomationValue(created)},
                                  {"availability", AutomationValue(created ? "available" : "not_ready")}};
            AutomationObject authored;
            if (const auto *collider = registry.GetComponent<CCollider>(entity))
                authored.emplace("collider", ColliderValue(*collider));
            if (const auto *rigid = registry.GetComponent<CRigidBody>(entity))
                authored.emplace("rigidbody", AutomationValue(AutomationObject{{"_motion", AutomationValue(MotionName(rigid->_motion))},
                                                                               {"_mass", AutomationValue(rigid->_mass)},
                                                                               {"_gravity_scale", AutomationValue(rigid->_gravity_scale)},
                                                                               {"_allow_sleeping", AutomationValue(rigid->_allow_sleeping)},
                                                                               {"_continuous", AutomationValue(rigid->_continuous)}}));
            body.emplace("authored", AutomationValue(std::move(authored)));
            AutomationArray diagnostics;
            if (!result)
                diagnostics.emplace_back(Diagnostic(guid, diagnostic._code, diagnostic._property_path, result._message, diagnostic._suggestion));
            if (result && !created && physics != nullptr)
            {
                Physics3DResult failure;
                if (physics->ReadCreationFailure(registry, entity, failure))
                {
                    body["availability"] = AutomationValue("creation_failed");
                    auto creation = Diagnostic(guid, "body_creation_failed", "applied", failure._message,
                                               "Resolve the reported native creation error, then retry at the normal synchronization safe point.");
                    creation.SetMember("physics_error", AutomationValue(PhysicsErrorName(failure._error)));
                    diagnostics.emplace_back(std::move(creation));
                }
            }
            AutomationValue applied;
            if (created)
            {
                Physics3DBodyDesc actual;
                const auto read = physics->ReadBodyDescription(entity, actual);
                if (read)
                {
                    const char *shape = actual._shape == EPhysics3DShape::kBox ? "kBox" : actual._shape == EPhysics3DShape::kSphere ? "kSphere" : "kCapsule";
                    applied = AutomationValue(AutomationObject{{"shape", AutomationValue(shape)},
                                                               {"motion", AutomationValue(MotionName(actual._motion))},
                                                               {"center", ToAutomationValue(actual._center)},
                                                               {"half_extents", ToAutomationValue(actual._half_extents)},
                                                               {"radius", AutomationValue(actual._radius)},
                                                               {"cylinder_half_height", AutomationValue(actual._cylinder_half_height)},
                                                               {"capsule_axis", AutomationValue(static_cast<u32>(actual._capsule_axis))},
                                                               {"position", ToAutomationValue(actual._pose._position)},
                                                               {"rotation", ToAutomationValue(actual._pose._rotation)},
                                                               {"mass", AutomationValue(actual._mass)}});
                }
                else
                    diagnostics.emplace_back(Diagnostic(guid, "applied_read_unavailable", "applied", read._message, "Retry at the owner safe point."));
            }
            body.emplace("applied", std::move(applied));
            // M1 does not infer creation failure from a stale diagnostic string, nor perform implicit synchronization.
            body.emplace("diagnostics", AutomationValue(std::move(diagnostics)));
            bodies.emplace_back(AutomationValue(std::move(body)));
        }
        AutomationArray characters;
        bool truncated = false;
        if (std::any_of(guids.begin(), guids.end(), [&](const Guid &guid) { return registry.HasComponent<CCharacterController3D>(scene->FindEntity(guid)); }))
        {
            auto selection = arguments;
            selection.emplace("max_items", AutomationValue(128u));
            const auto domain = Snapshot(scene, selection);
            if (!domain._success)
            {
                return domain;
            }
            characters = domain._data.AsObject().at("characters").AsArray();
            truncated = domain._data.AsObject().at("truncated").AsBool();
        }
        return AutomationResult::Ok(AutomationValue(AutomationObject{{"schema_version", AutomationValue(1u)},
                                                                     {"source", AutomationValue("authored")},
                                                                     {"scene_guid", AutomationValue(scene->AssetGuid().ToString())},
                                                                     {"scene_revision", AutomationValue(scene->EditRevision())},
                                                                     {"bodies", AutomationValue(std::move(bodies))},
                                                                     {"characters", AutomationValue(std::move(characters))},
                                                                     {"truncated", AutomationValue(truncated)}}));
    }

    AutomationResult AutomationPhysicsService::Fit(EditorAutomationContext &context, const AutomationObject &arguments, bool apply)
    {
        if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
            return AutomationResult::Fail(AutomationErrors::kGameplayBusy, "M1 authoring requires Edit mode; stop Play/Simulate first");
        Vector<Guid> guids;
        if (!Fields(arguments, {"entity_guids", "shape", "motion", "padding", "axis", "overwrite", "is_trigger", "expected_scene_revision", "scene_guid"}) ||
            !EntityGuids(arguments, guids) || !arguments.contains("shape") || !arguments.at("shape").IsString() || !arguments.contains("motion") ||
            !arguments.at("motion").IsString())
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Expected shape, explicit motion and unique entity_guids (1..128)");
        const String shape_name = arguments.at("shape").AsString(), motion_name = arguments.at("motion").AsString();
        if ((shape_name != "box" && shape_name != "sphere" && shape_name != "capsule") ||
            (motion_name != "static" && motion_name != "dynamic" && motion_name != "kinematic"))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unsupported shape or motion intent");
        const auto shape = shape_name == "box" ? EColliderType::kBox : shape_name == "sphere" ? EColliderType::kSphere : EColliderType::kCapsule;
        const auto motion = motion_name == "static"    ? EPhysics3DMotion::kStatic
                            : motion_name == "dynamic" ? EPhysics3DMotion::kDynamic
                                                       : EPhysics3DMotion::kKinematic;
        float padding = 0;
        if (arguments.contains("padding") && !Number(arguments.at("padding"), 0, 10000, padding))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "padding must be finite nonnegative local metres (max 10000)");
        int axis = -1;
        if (arguments.contains("axis"))
        {
            const auto &value = arguments.at("axis");
            if (!value.IsInt() || value.AsFloat() < -1.0 || value.AsFloat() > 2.0)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "axis must be -1/0/1/2");
            axis = static_cast<int>(value.AsInt());
        }
        for (const char *field: {"overwrite", "is_trigger"})
        {
            if (arguments.contains(field) && !arguments.at(field).IsBool())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "overwrite/is_trigger must be booleans");
        }
        const bool overwrite = arguments.contains("overwrite") && arguments.at("overwrite").AsBool();
        const bool trigger = arguments.contains("is_trigger") && arguments.at("is_trigger").AsBool();
        Scene *scene = SceneMgr::Get().ActiveScene();
        if (!scene)
            return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "No active scene");
        const auto scene_it = arguments.find("scene_guid");
        if ((apply && scene_it == arguments.end()) || (scene_it != arguments.end() && !scene_it->second.IsString()))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Apply requires scene_guid from preview");
        if (scene_it != arguments.end() && scene_it->second.AsString() != scene->AssetGuid().ToString())
            return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Active scene identity changed since preview");
        const auto revision_it = arguments.find("expected_scene_revision");
        if (revision_it != arguments.end() && (!revision_it->second.IsInt() || revision_it->second.AsInt(-1) < 0))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "expected_scene_revision must be a nonnegative integer");
        if (apply && revision_it == arguments.end())
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Apply requires expected_scene_revision from preview");
        if (revision_it != arguments.end() && revision_it->second.AsUInt() != scene->EditRevision())
            return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Scene changed since preview");
        AutomationArray proposals, diagnostics, operations;
        bool valid = true;
        auto &registry = scene->GetRegister();
        for (const Guid &guid: guids)
        {
            const Entity entity = scene->FindEntity(guid);
            const auto *existing = registry.GetComponent<CCollider>(entity);
            AutomationObject proposal{{"entity_guid", AutomationValue(guid.ToString())},
                                      {"existing_collider", existing ? ColliderValue(*existing) : AutomationValue{}}};
            if (existing && !overwrite)
            {
                proposal.emplace("skipped", AutomationValue(true));
                proposals.emplace_back(AutomationValue(std::move(proposal)));
                continue;
            }
            const auto *mesh = registry.GetComponent<StaticMeshComponent>(entity);
            if (entity == kInvalidEntity || !mesh || !mesh->_p_mesh || mesh->_p_mesh->BoundBox().empty())
            {
                valid = false;
                diagnostics.emplace_back(Diagnostic(guid, "missing_mesh_bounds", "StaticMeshComponent", "No loaded mesh local bounds",
                                                    "Assign/load a mesh with valid local bounds."));
                continue;
            }
            Physics3DAuthoringConfiguration candidate;
            if (existing)
                candidate._collider = *existing;
            if (const auto *rigid = registry.GetComponent<CRigidBody>(entity))
            {
                candidate._has_rigidbody = true;
                candidate._rigidbody = *rigid;
            }
            candidate._has_rigidbody |= motion != EPhysics3DMotion::kStatic;
            candidate._rigidbody._motion = motion;
            candidate._collider._is_trigger = trigger;
            const auto &bounds = mesh->_p_mesh->GetBoundBox();
            auto result = Physics3DAuthoring::FitCollider(bounds._min, bounds._max, shape, padding, axis, candidate._collider);
            Physics3DConfigurationDiagnostic diagnostic{"invalid_bounds", "StaticMeshComponent", "Correct mesh bounds/padding or choose a supported shape."};
            Physics3DBodyDesc description;
            if (result)
                result = Physics3DAuthoring::Describe(registry, entity, scene->SceneRoot(), description, diagnostic, &candidate);
            if (!result)
            {
                valid = false;
                diagnostics.emplace_back(Diagnostic(guid, diagnostic._code, diagnostic._property_path, result._message, diagnostic._suggestion));
                continue;
            }
            proposal.emplace("collider", ColliderValue(candidate._collider));
            proposal.emplace("motion", AutomationValue(MotionName(motion)));
            proposal.emplace("fit", AutomationValue(shape == EColliderType::kCapsule ? "conservative_local_capsule" : "local_bounds"));
            if (shape == EColliderType::kCapsule)
                proposal.emplace("warning", AutomationValue("Capsule encloses local bounds; nonuniform scale retains round-cap semantics "
                                                            "and may not enclose stretched mesh."));
            proposals.emplace_back(AutomationValue(std::move(proposal)));
            const auto *current_rigid = registry.GetComponent<CRigidBody>(entity);
            if (existing && existing->_type == candidate._collider._type && existing->_center == candidate._collider._center &&
                existing->_param == candidate._collider._param && existing->_is_trigger == trigger &&
                ((!candidate._has_rigidbody && !current_rigid) || (current_rigid && current_rigid->_motion == motion)))
            {
                proposals.back().SetMember("skipped", AutomationValue(true));
                proposals.back().SetMember("reason", AutomationValue("unchanged"));
                continue;
            }
            const String entity_guid = guid.ToString();
            if (!existing)
                Operation(operations, "scene.add_component",
                          {{"entity_guid", AutomationValue(entity_guid)}, {"component_type", AutomationValue("Ailu.ECS.CCollider")}});
            SetField(operations, entity_guid, "Ailu.ECS.CCollider", "_type", AutomationValue(ShapeName(shape)));
            SetField(operations, entity_guid, "Ailu.ECS.CCollider", "_center", ToAutomationValue(candidate._collider._center));
            SetField(operations, entity_guid, "Ailu.ECS.CCollider", "_param", ToAutomationValue(candidate._collider._param));
            SetField(operations, entity_guid, "Ailu.ECS.CCollider", "_is_trigger", AutomationValue(trigger));
            if (candidate._has_rigidbody)
            {
                if (!registry.HasComponent<CRigidBody>(entity))
                    Operation(operations, "scene.add_component",
                              {{"entity_guid", AutomationValue(entity_guid)}, {"component_type", AutomationValue("Ailu.ECS.CRigidBody")}});
                SetField(operations, entity_guid, "Ailu.ECS.CRigidBody", "_motion", AutomationValue(MotionName(motion)));
            }
        }
        if (!valid)
            operations.clear();// Invalid previews never expose a partially applicable batch.
        AutomationObject transaction{{"label", AutomationValue("Fit 3D colliders")},
                                     {"expected_scene_revision", AutomationValue(scene->EditRevision())},
                                     {"operations", AutomationValue(std::move(operations))}};
        if (apply)
        {
            if (!valid)
            {
                auto error = AutomationError::Make(AutomationErrors::kInvalidArgument, "Fit batch invalid; no changes applied");
                error._details.emplace("diagnostics", AutomationValue(std::move(diagnostics)));
                return AutomationResult::Fail(std::move(error));
            }
            if (transaction.at("operations").AsArray().empty())
                return AutomationResult::Ok(AutomationValue(AutomationObject{{"applied", AutomationValue(false)}, {"reason", AutomationValue("all_skipped")}}));
            if (!context._registry)
                return AutomationResult::Fail(AutomationErrors::kInternalError, "Missing owning Automation registry");
            return context._registry->Invoke("editor.apply_transaction", context, transaction);
        }
        return AutomationResult::Ok(AutomationValue(AutomationObject{{"source", AutomationValue("authored")},
                                                                     {"valid", AutomationValue(valid)},
                                                                     {"scene_guid", AutomationValue(scene->AssetGuid().ToString())},
                                                                     {"scene_revision", AutomationValue(scene->EditRevision())},
                                                                     {"proposals", AutomationValue(std::move(proposals))},
                                                                     {"diagnostics", AutomationValue(std::move(diagnostics))},
                                                                     {"transaction", AutomationValue(std::move(transaction))}}));
    }

    namespace
    {
        bool ObservationLimit(const AutomationObject &arguments, u32 &limit)
        {
            limit = 64;
            const auto found = arguments.find("max_items");
            if (found == arguments.end())
            {
                return true;
            }
            if (!found->second.IsInt() || found->second.AsFloat() < 1 || found->second.AsFloat() > 128)
            {
                return false;
            }
            limit = static_cast<u32>(found->second.AsInt());
            return true;
        }
        bool Coordinates(const AutomationValue &value, u32 dimension, Vector3f &out)
        {
            if (!value.IsArray() || value.AsArray().size() != dimension)
            {
                return false;
            }
            out = Vector3f(0);
            for (u32 index = 0; index < dimension; ++index)
            {
                if (!Number(value.AsArray()[index], -1e6, 1e6, out[index]))
                {
                    return false;
                }
            }
            return true;
        }
        AutomationValue Applied3D(const Physics3DBodySnapshot &value, u64 step)
        {
            const auto &body = value._description;
            const char *shape = body._shape == EPhysics3DShape::kBox ? "box" : body._shape == EPhysics3DShape::kSphere ? "sphere" : "capsule";
            return AutomationValue(AutomationObject{{"motion", AutomationValue(MotionName(body._motion))},
                                                    {"shape", AutomationValue(shape)},
                                                    {"position", ToAutomationValue(body._pose._position)},
                                                    {"rotation", ToAutomationValue(body._pose._rotation)},
                                                    {"linear_velocity", ToAutomationValue(value._linear_velocity)},
                                                    {"angular_velocity", ToAutomationValue(value._angular_velocity)},
                                                    {"sleeping", AutomationValue(value._sleeping)},
                                                    {"center", ToAutomationValue(body._center)},
                                                    {"half_extents", ToAutomationValue(body._half_extents)},
                                                    {"radius", AutomationValue(body._radius)},
                                                    {"cylinder_half_height", AutomationValue(body._cylinder_half_height)},
                                                    {"capsule_axis", AutomationValue(u32(body._capsule_axis))},
                                                    {"layer", AutomationValue(body._layer)},
                                                    {"mask", AutomationValue(body._mask)},
                                                    {"is_trigger", AutomationValue(body._is_trigger)},
                                                    {"world_epoch", AutomationValue(std::to_string(value._world_epoch))},
                                                    {"physics_step", AutomationValue(std::to_string(step))},
                                                    {"linear_damping", AutomationValue(body._linear_damping)},
                                                    {"angular_damping", AutomationValue(body._angular_damping)}});
        }
        AutomationValue Applied2D(const Physics2DBodySnapshot &value)
        {
            AutomationArray shapes;
            for (const auto &shape: value._shapes)
            {
                AutomationArray points;
                for (const auto &point: shape._points)
                {
                    points.emplace_back(ToAutomationValue(point));
                }
                shapes.emplace_back(AutomationObject{{"shape", AutomationValue(shape._shape)},
                                                     {"center", ToAutomationValue(shape._center)},
                                                     {"points", AutomationValue(std::move(points))},
                                                     {"radius", AutomationValue(shape._radius)},
                                                     {"layer", AutomationValue(shape._layer)},
                                                     {"mask", AutomationValue(shape._mask)},
                                                     {"is_trigger", AutomationValue(shape._is_trigger)}});
            }
            const char *motion = value._motion == EBody2DType::kDynamic ? "kDynamic" : value._motion == EBody2DType::kKinematic ? "kKinematic" : "kStatic";
            return AutomationValue(AutomationObject{{"motion", AutomationValue(motion)},
                                                    {"position", ToAutomationValue(value._position)},
                                                    {"rotation", AutomationValue(value._rotation)},
                                                    {"linear_velocity", ToAutomationValue(value._linear_velocity)},
                                                    {"angular_velocity", AutomationValue(value._angular_velocity)},
                                                    {"sleeping", AutomationValue(value._sleeping)},
                                                    {"shapes", AutomationValue(std::move(shapes))},
                                                    {"shapes_truncated", AutomationValue(value._shapes_truncated)},
                                                    {"world_epoch", AutomationValue(std::to_string(value._world_epoch))}});
        }
    }// namespace

    AutomationResult AutomationPhysicsService::Snapshot(Scene *runtime_scene, const AutomationObject &arguments)
    {
        u32 limit;
        if (!Fields(arguments, {"max_items", "entity_guids"}) || !ObservationLimit(arguments, limit))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Expected max_items1..128 and optional unique entity_guids0..128");
        }
        Vector<Guid> selected;
        const auto selectors = arguments.find("entity_guids");
        const bool explicit_selection = selectors != arguments.end();
        if (explicit_selection)
        {
            if (!selectors->second.IsArray() || (!selectors->second.AsArray().empty() && !EntityGuids(arguments, selected)))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guids must contain unique valid GUIDs");
            }
        }
        if (runtime_scene == nullptr)
        {
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"available", AutomationValue(false)},
                                                                         {"reason", AutomationValue("not_ready")},
                                                                         {"bodies", AutomationValue(AutomationArray{})},
                                                                         {"characters", AutomationValue(AutomationArray{})},
                                                                         {"diagnostics", AutomationValue(AutomationArray{})},
                                                                         {"truncated", AutomationValue(false)}}));
        }
        auto &registry = runtime_scene->GetRegister();
        if (!explicit_selection)
        {
            for (const Entity entity: runtime_scene->EntityView())
            {
                if (registry.HasComponent<CCollider>(entity) || registry.HasComponent<CRigidBody>(entity) ||
                    registry.HasComponent<Collider2DComponent>(entity) || registry.HasComponent<RigidBody2DComponent>(entity))
                {
                    selected.emplace_back(runtime_scene->GetEntityGuid(entity));
                    if (selected.size() > limit)
                    {
                        break;
                    }
                }
            }
        }
        if (!explicit_selection)
        {
            for (const Entity entity: runtime_scene->EntityView())
            {
                if (registry.HasComponent<CCharacterController3D>(entity) && !registry.HasComponent<CCollider>(entity) &&
                    !registry.HasComponent<CRigidBody>(entity) && !registry.HasComponent<Collider2DComponent>(entity) &&
                    !registry.HasComponent<RigidBody2DComponent>(entity))
                {
                    selected.emplace_back(runtime_scene->GetEntityGuid(entity));
                    if (selected.size() > limit)
                    {
                        break;
                    }
                }
            }
        }
        AutomationArray bodies;
        AutomationArray characters;
        bool truncated = false;
        for (const Guid &guid: selected)
        {
            const Entity entity = runtime_scene->FindEntity(guid);
            const bool live = registry.IsAlive(entity) && !runtime_scene->IsEntityPendingDelete(entity);
            const bool is_3d = live && (registry.HasComponent<CCollider>(entity) || registry.HasComponent<CRigidBody>(entity));
            const bool is_2d = live && (registry.HasComponent<Collider2DComponent>(entity) || registry.HasComponent<RigidBody2DComponent>(entity));
            for (u32 dimension: {3u, 2u})
            {
                if (live && !is_3d && !is_2d && registry.HasComponent<CCharacterController3D>(entity))
                {
                    continue;
                }
                if ((dimension == 3 && !is_3d && is_2d) || (dimension == 2 && !is_2d))
                {
                    continue;
                }
                if (bodies.size() == limit)
                {
                    truncated = true;
                    break;
                }
                AutomationValue applied;
                AutomationObject authored;
                AutomationArray diagnostics;
                bool configured = false, created = false;
                String availability = live ? "not_ready" : "not_found";
                if (dimension == 3)
                {
                    auto *physics = registry.GetSystem<Physics3DSystem>();
                    Physics3DBodyDesc description;
                    Physics3DConfigurationDiagnostic diagnostic;
                    const auto validation = Physics3DAuthoring::Describe(registry, entity, runtime_scene->SceneRoot(), description, diagnostic);
                    configured = bool(validation);
                    created = live && physics != nullptr && physics->HasBody(entity);
                    if (const auto *collider = registry.GetComponent<CCollider>(entity))
                    {
                        authored.emplace("collider", ColliderValue(*collider));
                    }
                    if (const auto *rigid = registry.GetComponent<CRigidBody>(entity))
                    {
                        authored.emplace("rigidbody", AutomationValue(AutomationObject{{"motion", AutomationValue(MotionName(rigid->_motion))},
                                                                                       {"mass", AutomationValue(rigid->_mass)},
                                                                                       {"gravity_scale", AutomationValue(rigid->_gravity_scale)}}));
                    }
                    if (!validation)
                    {
                        availability = diagnostic._code;
                        diagnostics.emplace_back(Diagnostic(guid, diagnostic._code, diagnostic._property_path, validation._message, diagnostic._suggestion));
                    }
                    Physics3DBodySnapshot state;
                    if (live && physics != nullptr && physics->ReadBodySnapshot(registry, entity, state))
                    {
                        applied = Applied3D(state, physics->GetStepCount());
                        availability = "available";
                    }
                    else if (configured && physics != nullptr)
                    {
                        Physics3DResult failure;
                        if (physics->ReadCreationFailure(registry, entity, failure))
                        {
                            availability = "creation_failed";
                            diagnostics.emplace_back(Diagnostic(guid, "body_creation_failed", "applied", failure._message, "Repair native creation failure."));
                        }
                    }
                }
                else
                {
                    const bool enabled = registry.IsEntityEnabled(entity) && registry.IsComponentEnabled<TransformComponent>(entity) &&
                                         registry.IsComponentEnabled<Collider2DComponent>(entity) &&
                                         (!registry.HasComponent<RigidBody2DComponent>(entity) || registry.IsComponentEnabled<RigidBody2DComponent>(entity));
                    const bool active_3d = registry.IsComponentEnabled<CCollider>(entity) &&
                                           (!registry.HasComponent<CRigidBody>(entity) || registry.IsComponentEnabled<CRigidBody>(entity));
                    configured = registry.HasComponent<Collider2DComponent>(entity) && enabled && !active_3d;
                    auto *physics = registry.GetSystem<Physics2DSystem>();
                    created = physics != nullptr && physics->World().IsValidBody(entity);
                    if (const auto *rigid = registry.GetComponent<RigidBody2DComponent>(entity))
                    {
                        authored.emplace("motion", AutomationValue(u32(rigid->_type)));
                    }
                    bool unsupported_shape = false;
                    if (const auto *collider = registry.GetComponent<Collider2DComponent>(entity))
                    {
                        authored.emplace("shape_count", AutomationValue(u64(collider->_shapes.size())));
                        AutomationArray shapes;
                        for (const auto &shape: collider->_shapes)
                        {
                            if (shapes.size() == 128)
                            {
                                truncated = true;
                                break;
                            }
                            unsupported_shape = unsupported_shape || (shape._type != ECollider2DShape::kBox && shape._type != ECollider2DShape::kCircle &&
                                                                      shape._type != ECollider2DShape::kCapsule);
                            shapes.emplace_back(AutomationObject{{"shape", AutomationValue(u32(shape._type))},
                                                                 {"center", ToAutomationValue(shape._center)},
                                                                 {"size", ToAutomationValue(shape._size)},
                                                                 {"radius", AutomationValue(shape._radius)},
                                                                 {"height", AutomationValue(shape._height)},
                                                                 {"rotation", AutomationValue(shape._rotation)},
                                                                 {"layer", AutomationValue(shape._layer)},
                                                                 {"is_trigger", AutomationValue(shape._is_trigger)}});
                        }
                        authored.emplace("shapes", AutomationValue(std::move(shapes)));
                    }
                    Physics2DBodySnapshot state;
                    if (configured && physics != nullptr && physics->World().ReadBodySnapshot(entity, state))
                    {
                        truncated = truncated || state._shapes_truncated;
                        applied = Applied2D(state);
                        availability = "available";
                    }
                    else if (!configured)
                    {
                        availability = !enabled ? "disabled" : active_3d ? "dimension_conflict" : "missing_collider";
                        diagnostics.emplace_back(Diagnostic(guid, availability, "components", "2D body unavailable", "Enable one valid physics dimension."));
                    }
                    if (unsupported_shape)
                    {
                        configured = false;
                        availability = "unsupported";
                        diagnostics.emplace_back(Diagnostic(guid, "unsupported_shape", "Collider2D._shapes",
                                                            "Authored polygon/chain is not created by this backend",
                                                            "Choose the supported Box, Circle or Capsule; inspect applied geometry separately."));
                    }
                }
                bodies.emplace_back(AutomationObject{{"entity_guid", AutomationValue(guid.ToString())},
                                                     {"dimension", AutomationValue(dimension)},
                                                     {"configured", AutomationValue(configured)},
                                                     {"body_created", AutomationValue(created)},
                                                     {"availability", AutomationValue(availability)},
                                                     {"authored", AutomationValue(std::move(authored))},
                                                     {"applied", std::move(applied)},
                                                     {"diagnostics", AutomationValue(std::move(diagnostics))}});
            }
        }
        auto *physics = registry.GetSystem<Physics3DSystem>();
        for (const Guid &guid: selected)
        {
            const Entity entity = runtime_scene->FindEntity(guid);
            if (!registry.HasComponent<CCharacterController3D>(entity))
            {
                continue;
            }
            if (bodies.size() + characters.size() == limit)
            {
                truncated = true;
                break;
            }
            const auto &component = *registry.GetComponent<CCharacterController3D>(entity);
            AutomationObject authored{{"radius", AutomationValue(component._radius)},
                                      {"cylinder_half_height", AutomationValue(component._cylinder_half_height)},
                                      {"center", ToAutomationValue(component._center)},
                                      {"step_height", AutomationValue(component._step_height)},
                                      {"max_slope_degrees", AutomationValue(component._max_slope_degrees)},
                                      {"gravity", AutomationValue(component._gravity)},
                                      {"max_speed", AutomationValue(component._max_speed)},
                                      {"jump_speed", AutomationValue(component._jump_speed)},
                                      {"layer", AutomationValue(component._layer)},
                                      {"mask", AutomationValue(component._mask)}};
            Physics3DCharacterDesc description;
            Physics3DConfigurationDiagnostic diagnostic;
            const auto validation = Physics3DAuthoring::DescribeCharacter(registry, entity, runtime_scene->SceneRoot(), description, diagnostic);
            const bool live = registry.IsAlive(entity) && !runtime_scene->IsEntityPendingDelete(entity);
            String availability = validation ? "not_ready" : diagnostic._code;
            AutomationValue applied;
            AutomationArray diagnostics;
            if (!validation)
            {
                diagnostics.emplace_back(Diagnostic(guid, diagnostic._code, diagnostic._property_path, validation._message, diagnostic._suggestion));
            }
            Physics3DCharacterSnapshot state;
            if (live && physics && physics->ReadCharacterSnapshot(registry, entity, state))
            {
                bool complete = state._contacts_available && !state._contacts_truncated;
                String support;
                if (state._support_entity != kInvalidEntity)
                {
                    if (!registry.IsAlive(state._support_entity) || runtime_scene->IsEntityPendingDelete(state._support_entity))
                    {
                        complete = false;
                    }
                    else
                    {
                        const auto support_guid = runtime_scene->GetEntityGuid(state._support_entity);
                        complete &= support_guid.IsValid();
                        support = support_guid.IsValid() ? support_guid.ToString() : String{};
                    }
                }
                AutomationArray triggers;
                for (const auto other: state._trigger_entities)
                {
                    if (!registry.IsAlive(other) || runtime_scene->IsEntityPendingDelete(other))
                    {
                        complete = false;
                    }
                    else
                    {
                        const auto trigger_guid = runtime_scene->GetEntityGuid(other);
                        if (trigger_guid.IsValid())
                        {
                            triggers.emplace_back(trigger_guid.ToString());
                        }
                        else
                        {
                            complete = false;
                        }
                    }
                }
                const char *ground = state._ground_state == EPhysics3DGroundState::kOnGround        ? "on_ground"
                                     : state._ground_state == EPhysics3DGroundState::kOnSteepGround ? "on_steep_ground"
                                     : state._ground_state == EPhysics3DGroundState::kNotSupported  ? "not_supported"
                                                                                                    : "in_air";
                applied = AutomationValue(AutomationObject{{"position", ToAutomationValue(state._description._pose._position)},
                                                           {"rotation", ToAutomationValue(state._description._pose._rotation)},
                                                           {"velocity", ToAutomationValue(state._velocity)},
                                                           {"ground_state", AutomationValue(ground)},
                                                           {"grounded", AutomationValue(state.IsGrounded())},
                                                           {"ground_normal", ToAutomationValue(state._ground_normal)},
                                                           {"blocked", AutomationValue(state._blocked)},
                                                           {"support_entity_guid", AutomationValue(support)},
                                                           {"trigger_entity_guids", AutomationValue(std::move(triggers))},
                                                           {"contacts_available", AutomationValue(complete)},
                                                           {"contacts_truncated", AutomationValue(state._contacts_truncated)},
                                                           {"world_epoch", AutomationValue(std::to_string(state._world_epoch))},
                                                           {"physics_step", AutomationValue(std::to_string(physics->GetStepCount()))}});
                availability = "available";// Native origin/velocity remain readable independently of cached contact proof.
            }
            characters.emplace_back(AutomationObject{{"entity_guid", AutomationValue(guid.ToString())},
                                                     {"dimension", AutomationValue(3u)},
                                                     {"configured", AutomationValue(bool(validation))},
                                                     {"character_created", AutomationValue(physics && physics->HasCharacter(entity))},
                                                     {"availability", AutomationValue(availability)},
                                                     {"authored", AutomationValue(std::move(authored))},
                                                     {"applied", std::move(applied)},
                                                     {"diagnostics", AutomationValue(std::move(diagnostics))}});
        }
        AutomationArray names, authored_masks, runtime_masks;
        const auto &configuration = runtime_scene->GetPhysics3DCollisionConfig();
        for (u32 index = 0; index < 32; ++index)
        {
            names.emplace_back(configuration._names[index]);
            authored_masks.emplace_back(configuration._masks[index]);
        }
        std::array<uint32_t, 32> masks;
        const bool has_runtime = physics && bool(physics->ReadLayerCollisionMasks(masks));
        if (has_runtime)
        {
            for (const auto mask: masks)
            {
                runtime_masks.emplace_back(mask);
            }
        }
        AutomationObject layers{{"authored_names", AutomationValue(std::move(names))},
                                {"authored_masks", AutomationValue(std::move(authored_masks))},
                                {"runtime_available", AutomationValue(has_runtime)},
                                {"runtime_masks", has_runtime ? AutomationValue(std::move(runtime_masks)) : AutomationValue{}},
                                {"world_epoch", AutomationValue(std::to_string(physics ? physics->GetWorldEpoch() : 0))}};
        return AutomationResult::Ok(AutomationValue(AutomationObject{{"available", AutomationValue(true)},
                                                                     {"source", AutomationValue("runtime")},
                                                                     {"bodies", AutomationValue(std::move(bodies))},
                                                                     {"characters", AutomationValue(std::move(characters))},
                                                                     {"layers", AutomationValue(std::move(layers))},
                                                                     {"diagnostics", AutomationValue(AutomationArray{})},
                                                                     {"truncated", AutomationValue(truncated)}}));
    }

    AutomationResult AutomationPhysicsService::Query(Scene *runtime_scene, const AutomationObject &arguments)
    {
        u32 limit;
        if (!Fields(arguments, {"dimension", "kind", "world_epoch", "origin", "direction", "max_distance", "radius", "half_extents", "rotation", "layer_mask",
                                "include_triggers", "exclude_entity_guid", "max_items"}) ||
            !ObservationLimit(arguments, limit))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown query field or invalid max_items");
        }
        const auto dim = arguments.find("dimension"), kind_it = arguments.find("kind"), epoch_it = arguments.find("world_epoch");
        if (dim == arguments.end() || !dim->second.IsInt() || (dim->second.AsInt() != 2 && dim->second.AsInt() != 3) || kind_it == arguments.end() ||
            !kind_it->second.IsString() || epoch_it == arguments.end() || !epoch_it->second.IsString())
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Query requires dimension2/3, kind and exact world_epoch string");
        }
        const u32 dimension = static_cast<u32>(dim->second.AsInt());
        const String kind = kind_it->second.AsString();
        const bool overlap = kind == "overlap_box";
        const bool cast = kind == (dimension == 3 ? "spherecast" : "circlecast");
        if (kind != "raycast" && !overlap && !cast)
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unsupported dimension/query kind");
        }
        if ((overlap && (arguments.contains("direction") || arguments.contains("max_distance") || arguments.contains("radius"))) ||
            (!overlap && (arguments.contains("half_extents") || arguments.contains("rotation"))) || (!cast && arguments.contains("radius")))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Query fields do not match the selected kind");
        }
        Vector3f origin, direction, half_extents;
        float distance = 0, radius = 0;
        if (!arguments.contains("origin") || !Coordinates(arguments.at("origin"), dimension, origin))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Query origin must be a finite dimension-matched vector");
        }
        if (!overlap &&
            (!arguments.contains("direction") || !Coordinates(arguments.at("direction"), dimension, direction) || SqrMagnitude(direction) <= 1e-12f ||
             !arguments.contains("max_distance") || !Number(arguments.at("max_distance"), 1e-6, 1e6, distance)))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Ray/cast requires nonzero finite direction and positive max_distance<=1e6");
        }
        if (cast && (!arguments.contains("radius") || !Number(arguments.at("radius"), 0.0001, 10000, radius)))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Cast requires a finite positive radius");
        }
        if (overlap && (!arguments.contains("half_extents") || !Coordinates(arguments.at("half_extents"), dimension, half_extents) || half_extents.x <= 0 ||
                        half_extents.y <= 0 || (dimension == 3 && half_extents.z <= 0)))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Overlap requires finite positive half_extents");
        }
        u32 layer_mask = ~0u;
        if (arguments.contains("layer_mask"))
        {
            const auto &mask = arguments.at("layer_mask");
            if (!mask.IsInt() || mask.AsFloat() < 0 || mask.AsFloat() > double(UINT32_MAX))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "layer_mask requires exact u32");
            }
            layer_mask = static_cast<u32>(mask.AsInt());
        }
        bool triggers = false;
        if (arguments.contains("include_triggers"))
        {
            if (!arguments.at("include_triggers").IsBool())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "include_triggers requires bool");
            }
            triggers = arguments.at("include_triggers").AsBool();
        }
        if (runtime_scene == nullptr)
        {
            return AutomationResult::Fail(AutomationErrors::kGameplayNotRunning, "No trusted runtime Scene");
        }
        auto &registry = runtime_scene->GetRegister();
        auto *physics3d = registry.GetSystem<Physics3DSystem>();
        auto *physics2d = registry.GetSystem<Physics2DSystem>();
        const u64 epoch = dimension == 3 ? (physics3d != nullptr ? physics3d->GetWorldEpoch() : 0) : (physics2d != nullptr ? physics2d->World().GetEpoch() : 0);
        if (epoch == 0 || epoch_it->second.AsString() != std::to_string(epoch))
        {
            return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Physics world is unavailable or world_epoch is stale");
        }
        AutomationArray hits;
        bool truncated = false;
        bool invalid_hit_identity = false;
        const auto append = [&](Entity entity, const AutomationObject &fields)
        {
            if (!registry.IsAlive(entity) || runtime_scene->IsEntityPendingDelete(entity))
            {
                invalid_hit_identity = true;
                return;
            }
            if (hits.size() == limit)
            {
                truncated = true;
                return;
            }
            AutomationObject value = fields;
            value.emplace("entity_guid", AutomationValue(runtime_scene->GetEntityGuid(entity).ToString()));
            hits.emplace_back(std::move(value));
        };
        if (dimension == 3)
        {
            Physics3DQueryFilter filter;
            filter._layer_mask = layer_mask;
            filter._include_triggers = triggers;
            if (arguments.contains("exclude_entity_guid"))
            {
                AutomationObject selectors{{"entity_guids", AutomationValue(AutomationArray{arguments.at("exclude_entity_guid")})}};
                Vector<Guid> ids;
                if (!EntityGuids(selectors, ids) || (filter._exclude_entity = runtime_scene->FindEntity(ids.front())) == kInvalidEntity)
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "exclude_entity_guid must resolve in the runtime Scene");
                }
            }
            Physics3DResult result;
            if (overlap)
            {
                Physics3DPose pose;
                pose._position = origin;
                if (arguments.contains("rotation"))
                {
                    const auto &rotation = arguments.at("rotation");
                    if (!rotation.IsArray() || rotation.AsArray().size() != 4)
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "3D rotation requires unit xyzw quaternion");
                    }
                    Vector3f xyz;
                    float quat_w;
                    const auto &array = rotation.AsArray();
                    if (!Number(array[0], -1, 1, xyz.x) || !Number(array[1], -1, 1, xyz.y) || !Number(array[2], -1, 1, xyz.z) ||
                        !Number(array[3], -1, 1, quat_w) || std::abs(SqrMagnitude(xyz) + quat_w * quat_w - 1) > 1e-5f)
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "3D rotation requires finite unit xyzw quaternion");
                    }
                    pose._rotation = Quaternion(xyz.x, xyz.y, xyz.z, quat_w);
                }
                std::vector<uint64_t> entities;
                result = physics3d->ReadOverlapBox(pose, half_extents, filter, entities);
                for (const auto entity: entities)
                {
                    append(entity, {});
                }
            }
            else
            {
                Physics3DQueryHit hit;
                result = cast ? physics3d->ReadSphereCast(origin, radius, direction, distance, filter, hit)
                              : physics3d->ReadRaycast(origin, direction, distance, filter, hit);
                if (result && hit._hit)
                {
                    append(hit._entity, {{"distance", AutomationValue(hit._distance)},
                                         {"point", ToAutomationValue(hit._point)},
                                         {"normal", ToAutomationValue(hit._normal)},
                                         {"initial_overlap", AutomationValue(hit._initial_overlap)}});
                }
            }
            if (!result)
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, result._message);
            }
        }
        else
        {
            if (arguments.contains("exclude_entity_guid"))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "2D exclusion is unsupported");
            }
            PhysicsQueryFilter filter{layer_mask, triggers};
            auto &world = physics2d->World();
            if (overlap)
            {
                float rotation = 0;
                if (arguments.contains("rotation") && !Number(arguments.at("rotation"), -1e6, 1e6, rotation))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "2D rotation requires finite radians");
                }
                Vector<OverlapHit2D> values;
                world.OverlapBox({Vector2f(origin.x, origin.y), Vector2f(half_extents.x * 2, half_extents.y * 2), rotation, filter}, values);
                for (const auto &hit: values)
                {
                    append(hit._entity, {});
                }
            }
            else
            {
                RaycastHit2D hit;
                const bool found = cast ? world.CircleCast({Vector2f(origin.x, origin.y), radius, Vector2f(direction.x, direction.y), distance, filter}, hit)
                                        : world.Raycast({Vector2f(origin.x, origin.y), Vector2f(direction.x, direction.y), distance, filter}, hit);
                if (found)
                {
                    append(hit._entity, {{"distance", AutomationValue(hit._distance)},
                                         {"point", ToAutomationValue(hit._point)},
                                         {"normal", ToAutomationValue(hit._normal)},
                                         {"initial_overlap", AutomationValue()}});
                }
            }
        }
        if (invalid_hit_identity)
        {
            return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict,
                                          "Query hit identity is pending deletion or stale; retry after the owner step");
        }
        return AutomationResult::Ok(AutomationValue(AutomationObject{
                {"available", AutomationValue(true)},
                {"world_epoch", AutomationValue(std::to_string(epoch))},
                {"hits", AutomationValue(std::move(hits))},
                {"truncated", AutomationValue(truncated)},
                {"initial_overlap_semantics", AutomationValue(dimension == 3 ? "distance_zero_with_zero_normal" : "2d_cast_ignores_initial_overlap")}}));
    }

    AutomationResult AutomationPhysicsService::Assert(Scene *runtime_scene, const AutomationObject &arguments)
    {
        if (arguments.contains("kind") && arguments.at("kind").IsString() && arguments.at("kind").AsString() == "character_state")
        {
            if (!Fields(arguments, {"kind", "entity_guid", "field", "expected", "tolerance", "other_entity_guid"}) || !arguments.contains("entity_guid") ||
                !arguments.contains("field") || !arguments.at("field").IsString() || !arguments.contains("expected"))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Character assertion requires entity_guid, field and expected");
            }
            const String field = arguments.at("field").AsString();
            const bool numeric = field == "position" || field == "velocity";
            const bool trigger = field == "trigger_overlap";
            const auto &expected = arguments.at("expected");
            Vector<Guid> selected;
            if (!EntityGuids({{"entity_guids", AutomationValue(AutomationArray{arguments.at("entity_guid")})}}, selected))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Character requires a valid entity GUID");
            }
            if ((!numeric && arguments.contains("tolerance")) || (!trigger && arguments.contains("other_entity_guid")) ||
                (field != "grounded" && field != "blocked" && field != "support_entity_guid" && !numeric && !trigger))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Character assertion fields do not match the selected state");
            }
            Vector3f expected_vector;
            float tolerance = 0;
            if (numeric &&
                (!Coordinates(expected, 3, expected_vector) || !arguments.contains("tolerance") || !Number(arguments.at("tolerance"), 1e-6, 1, tolerance)))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Character near assertion requires finite vec3 and tolerance0.000001..1");
            }
            if (((field == "grounded" || field == "blocked" || trigger) && !expected.IsBool()) || (field == "support_entity_guid" && !expected.IsString()))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Character expected type must match the selected state");
            }
            const auto snapshot = Snapshot(
                    runtime_scene, {{"max_items", AutomationValue(128u)}, {"entity_guids", AutomationValue(AutomationArray{arguments.at("entity_guid")})}});
            if (!snapshot._success)
            {
                return snapshot;
            }
            const auto &domain = snapshot._data.AsObject();
            const auto &characters = domain.at("characters").AsArray();
            if (!domain.at("available").AsBool() || domain.at("truncated").AsBool() || characters.empty())
            {
                return AutomationResult::Fail("not_ready", "Character state is missing or truncated");
            }
            const auto &character = characters.front().AsObject();
            if (!character.at("configured").AsBool() || character.at("availability").AsString() != "available" || !character.at("applied").IsObject())
            {
                return AutomationResult::Fail("not_ready", "Character state is not currently available: " + character.at("availability").AsString());
            }
            const auto &applied = character.at("applied").AsObject();
            if (!numeric && (!applied.at("contacts_available").AsBool() || applied.at("contacts_truncated").AsBool()))
            {
                return AutomationResult::Fail("physics_trace_incomplete", "Character contacts cannot prove this assertion");
            }
            const auto validate_other = [&](const AutomationValue &value) -> bool
            {
                Vector<Guid> ids;
                if (!runtime_scene || !EntityGuids({{"entity_guids", AutomationValue(AutomationArray{value})}}, ids))
                {
                    return false;
                }
                const Entity entity = runtime_scene->FindEntity(ids.front());
                auto *physics = runtime_scene->GetRegister().GetSystem<Physics3DSystem>();
                Physics3DBodySnapshot body;
                return physics && bool(physics->ReadBodySnapshot(runtime_scene->GetRegister(), entity, body)) && (!trigger || body._description._is_trigger);
            };
            AutomationValue actual;
            bool passed = false;
            if (trigger)
            {
                if (!arguments.contains("other_entity_guid") || !validate_other(arguments.at("other_entity_guid")))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Trigger target must be a currently available native sensor");
                }
                const auto &other = arguments.at("other_entity_guid").AsString();
                bool overlaps = false;
                for (const auto &value: applied.at("trigger_entity_guids").AsArray())
                {
                    overlaps |= value.AsString() == other;
                }
                actual = AutomationValue(overlaps);
                passed = overlaps == expected.AsBool();
            }
            else if (numeric)
            {
                actual = applied.at(field);
                Vector3f current;
                passed = Coordinates(actual, 3, current) && std::abs(current.x - expected_vector.x) <= tolerance &&
                         std::abs(current.y - expected_vector.y) <= tolerance && std::abs(current.z - expected_vector.z) <= tolerance;
            }
            else if (field == "support_entity_guid")
            {
                if (!expected.AsString().empty() && !validate_other(expected))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Expected support must be a currently available native body");
                }
                actual = applied.at(field);
                passed = actual.AsString() == expected.AsString();
            }
            else
            {
                actual = applied.at(field);
                passed = actual.AsBool() == expected.AsBool();
            }
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"passed", AutomationValue(passed)},
                                                                         {"field", AutomationValue(field)},
                                                                         {"actual", std::move(actual)},
                                                                         {"expected", expected}}));
        }
        if (!Fields(arguments, {"kind", "dimension", "entity_guid", "expected", "tolerance", "query"}) || !arguments.contains("kind") ||
            !arguments.at("kind").IsString() || !arguments.contains("expected"))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Invalid Physics assertion fields");
        }
        const String kind = arguments.at("kind").AsString();
        if ((kind == "query_hit" && !Fields(arguments, {"kind", "expected", "query"})) ||
            (kind == "body_created" && !Fields(arguments, {"kind", "dimension", "entity_guid", "expected"})) ||
            ((kind == "velocity_near" || kind == "pose_near") && !Fields(arguments, {"kind", "dimension", "entity_guid", "expected", "tolerance"})))
        {
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Assertion fields do not match its kind");
        }
        const auto &expected = arguments.at("expected");
        AutomationValue actual;
        bool passed = false;
        if (kind == "query_hit")
        {
            if (!expected.IsBool() || !arguments.contains("query") || !arguments.at("query").IsObject())
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "query_hit requires bool expected and query object");
            }
            const auto query = Query(runtime_scene, arguments.at("query").AsObject());
            if (!query._success)
            {
                return query;
            }
            const auto &value = query._data.AsObject();
            actual = AutomationValue(!value.at("hits").AsArray().empty());
            passed = !value.at("truncated").AsBool() && actual.AsBool() == expected.AsBool();
        }
        else
        {
            if (!arguments.contains("entity_guid") || !arguments.contains("dimension") || !arguments.at("dimension").IsInt() ||
                (arguments.at("dimension").AsInt() != 2 && arguments.at("dimension").AsInt() != 3))
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Body assertion requires entity_guid and dimension2/3");
            }
            const u32 dimension = static_cast<u32>(arguments.at("dimension").AsInt());
            const auto snapshot = Snapshot(runtime_scene, {{"entity_guids", AutomationValue(AutomationArray{arguments.at("entity_guid")})}});
            if (!snapshot._success)
            {
                return snapshot;
            }
            const auto &domain = snapshot._data.AsObject();
            const AutomationObject *body = nullptr;
            for (const auto &value: domain.at("bodies").AsArray())
            {
                if (value.AsObject().at("dimension").AsInt() == dimension)
                {
                    body = &value.AsObject();
                    break;
                }
            }
            if (kind != "body_created" && kind != "velocity_near" && kind != "pose_near")
            {
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Unknown Physics assertion kind");
            }
            if (kind == "body_created")
            {
                if (!expected.IsBool())
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "body_created expects bool");
                }
                actual = body == nullptr ? AutomationValue() : body->at("body_created");
                passed = !domain.at("truncated").AsBool() && body != nullptr && body->at("availability").AsString() == "available" &&
                         actual.AsBool() == expected.AsBool();
            }
            else
            {
                Vector3f wanted;
                float tolerance;
                if (!Coordinates(expected, dimension, wanted) || !arguments.contains("tolerance") || !Number(arguments.at("tolerance"), 1e-7, 1, tolerance))
                {
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                  "Near assertion requires finite dimension vector and positive tolerance<=1");
                }
                if (body != nullptr && body->at("configured").AsBool() && body->at("availability").AsString() == "available" && body->at("applied").IsObject())
                {
                    const auto &applied = body->at("applied").AsObject();
                    actual = applied.at(kind == "pose_near" ? "position" : "linear_velocity");
                    Vector3f observed;
                    passed = !domain.at("truncated").AsBool() && Coordinates(actual, dimension, observed) && Magnitude(observed - wanted) <= tolerance;
                }
            }
        }
        AutomationArray diagnostics;
        if (!passed)
        {
            diagnostics.emplace_back(AutomationObject{
                    {"code", AutomationValue("physics_assertion_failed")},
                    {"message", AutomationValue("Physics state unavailable, truncated or differs from expected")},
                    {"suggestion", AutomationValue("Inspect runtime body configuration, world epoch and collision filters; repair and replay.")}});
        }
        return AutomationResult::Ok(AutomationValue(AutomationObject{{"passed", AutomationValue(passed)},
                                                                     {"expected", expected},
                                                                     {"actual", std::move(actual)},
                                                                     {"diagnostics", AutomationValue(std::move(diagnostics))}}));
    }
}// namespace Ailu::Editor
