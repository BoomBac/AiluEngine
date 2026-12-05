#include "Automation/AutomationAnimationService.h"
#include "Animation/AnimationAuthoring.h"
#include "Animation/AnimationClipTrim.h"
#include "Animation/AnimationSystem.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "Project/ProjectManager.h"
#include "Render/Mesh.h"
#include "Render/Material.h"
#include "Animation/SkeletonAsset.h"
#include <filesystem>
#include <unordered_set>
#include "Automation/AutomationJson.h"
#include "Scene/Scene.h"
#include "Assets/Asset.h"
#include "Assets/AssetRegistry.h"
#include "Automation/AutomationReadModel.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/Path.h"
#include "Scene/Component.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <stdexcept>

namespace Ailu::Editor
{
    namespace
    {
        namespace Authoring = AnimationAuthoring;
        using Value = AutomationValue;
        using Body = AutomationObject;
        using Array = AutomationArray;

        struct InvalidInput : std::runtime_error
        {
            String _path;
            InvalidInput(String path, String message) : std::runtime_error(message), _path(std::move(path)) {}
        };

        void Fields(const Body &body, std::initializer_list<StringView> allowed)
        {
            for (const auto &[key, value] : body)
            {
                (void)value;
                if (std::find(allowed.begin(), allowed.end(), key) == allowed.end())
                    throw InvalidInput(key, "Unknown animation field.");
            }
        }

        // AutomationValue containers share storage. Patch working copies must not retain mutable caller-owned containers.
        Value CopyValue(const Value &value)
        {
            if (value.IsArray())
            {
                Array result;
                for (const auto &item : value.AsArray())
                    result.push_back(CopyValue(item));
                return Value(std::move(result));
            }
            if (value.IsObject())
            {
                Body result;
                for (const auto &[key, item] : value.AsObject())
                    result.emplace(key, CopyValue(item));
                return Value(std::move(result));
            }
            return value;
        }
        const Value &Required(const Body &body, const char *key)
        {
            const auto found = body.find(key);
            if (found == body.end())
                throw InvalidInput(key, "Required field is missing.");
            return found->second;
        }

        const Body &Object(const Value &value)
        {
            if (!value.IsObject())
                throw InvalidInput("object", "Expected an object.");
            return value.AsObject();
        }

        const Array &Items(const Value &value)
        {
            if (!value.IsArray() || value.AsArray().size() > 65534u)
                throw InvalidInput("array", "Expected an array with at most 65534 items.");
            return value.AsArray();
        }

        String Text(const Value &value)
        {
            if (!value.IsString() || value.AsString().size() > 1024u || value.AsString().find('\0') != String::npos)
                throw InvalidInput("text", "Expected bounded text without NUL.");
            return value.AsString();
        }

        f32 Number(const Value &value)
        {
            if (!value.IsNumber() || !std::isfinite(value.AsFloat()) || std::abs(value.AsFloat()) > std::numeric_limits<f32>::max())
                throw InvalidInput("number", "Expected finite float in range.");
            return static_cast<f32>(value.AsFloat());
        }

        f32 Number(const Body &body, const char *key, f32 fallback)
        {
            const auto found = body.find(key);
            return found == body.end() ? fallback : Number(found->second);
        }

        bool Boolean(const Body &body, const char *key, bool fallback)
        {
            const auto found = body.find(key);
            if (found == body.end())
                return fallback;
            if (!found->second.IsBool())
                throw InvalidInput(key, "Expected boolean.");
            return found->second.AsBool();
        }

        u64 Unsigned(const Value &value)
        {
            if (!value.IsInt() || (std::get_if<i64>(&value.StorageRef()) != nullptr && value.AsInt() < 0))
                throw InvalidInput("integer", "Expected nonnegative integer.");
            return value.AsUInt();
        }

        Guid Identity(const Value &value)
        {
            const String text = Text(value);
            if (text.starts_with("project://") || text.starts_with("engine://"))
            {
                const Asset *asset = ResourceMgr::Get().GetAsset(text);
                if (asset == nullptr)
                    throw InvalidInput("asset", "Asset URI is not registered.");
                return asset->GetGuid();
            }
            if (text.size() != 36u)
                throw InvalidInput("asset", "Expected stable asset GUID or registered URI.");
            for (size_t index = 0u; index < text.size(); ++index)
            {
                const char ch = text[index];
                const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
                if (separator ? ch != '-' : !((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')))
                    throw InvalidInput("asset", "Malformed GUID.");
            }
            Guid guid(text);
            if (!guid.IsValid() || guid.IsEmpty())
                throw InvalidInput("asset", "Asset GUID cannot be empty.");
            return guid;
        }

        Authoring::AssetResolver Resolver()
        {
            return [](const Guid &guid) -> Ref<Ailu::Object>
            {
                auto &resources = ResourceMgr::Get();
                const Asset *asset = resources.GetAsset(guid);
                return asset != nullptr && asset->_asset_type != nullptr ? resources.Load(asset->_asset_path, nullptr, asset->_asset_type) : nullptr;
            };
        }

        AutomationResult Invalid(const InvalidInput &input)
        {
            auto error = AutomationError::Make(AutomationErrors::kInvalidArgument, input.what());
            error._details.emplace("property_path", Value(input._path));
            return AutomationResult::Fail(std::move(error));
        }

        Value Diagnostics(const Authoring::Result &result)
        {
            Array diagnostics;
            for (const auto &item : result._diagnostics)
                diagnostics.emplace_back(Value(Body{{"code", Value(item._code)}, {"severity", Value(item._warning ? "warning" : "error")},
                    {"message", Value(item._message)}, {"target", Value("animation_asset")}, {"property_path", Value(item._property_path)}}));
            return Value(std::move(diagnostics));
        }

        AutomationResult Failure(const Authoring::Result &result)
        {
            auto error = AutomationError::Make("animation_validation_failed", "Animation candidate failed semantic validation.");
            error._details.emplace("diagnostics", Diagnostics(result));
            error._details.emplace("diagnostics_truncated", Value(result._truncated));
            return AutomationResult::Fail(std::move(error));
        }

        Vector2f Pair(const Value &value)
        {
            const auto &array = Items(value);
            if (array.size() != 2u)
                throw InvalidInput("vector", "Expected exactly two numbers.");
            return {Number(array[0]), Number(array[1])};
        }

        constexpr const char *kParameterTypes[] = {"float", "int", "bool", "trigger"};
        constexpr const char *kOperators[] = {"equal", "not_equal", "greater", "greater_equal", "less", "less_equal", "triggered"};
        template<size_t N>
        size_t Enum(const Value &value, const char *const (&names)[N])
        {
            const String text = Text(value);
            for (size_t index = 0u; index < N; ++index)
            {
                if (text == names[index])
                    return index;
            }
            throw InvalidInput("enum", "Unknown enum spelling.");
        }

        Authoring::MotionDescription Motion(const Body &body)
        {
            Fields(body, {"kind", "asset", "parameter", "parameter_y"});
            Authoring::MotionDescription motion;
            const String kind = Text(Required(body, "kind"));
            if (kind != "clip" && kind != "blend_space")
                throw InvalidInput("motion.kind", "Expected clip or blend_space.");
            motion._type = kind == "clip" ? EAnimationMotionType::kClip : EAnimationMotionType::kBlendSpace;
            motion._asset = Identity(Required(body, "asset"));
            if (body.contains("parameter"))
                motion._parameter = Text(Required(body, "parameter"));
            if (body.contains("parameter_y"))
                motion._parameter_y = Text(Required(body, "parameter_y"));
            return motion;
        }

        Authoring::StateDescription State(const Body &body)
        {
            Fields(body, {"name", "motion", "speed", "loop"});
            return {Text(Required(body, "name")), Motion(Object(Required(body, "motion"))), Number(body, "speed", 1.0f), Boolean(body, "loop", true)};
        }

        AnimationParameterDesc Parameter(const Body &body)
        {
            Fields(body, {"name", "type"});
            const String name = Text(Required(body, "name"));
            return {name, AnimationParameterNameHash(name), static_cast<EAnimationParameterType>(Enum(Required(body, "type"), kParameterTypes))};
        }

        Authoring::TransitionDescription Transition(const Body &body, const Vector<AnimationParameterDesc> &parameters)
        {
            Fields(body, {"from", "to", "conditions", "duration", "has_exit_time", "exit_time"});
            Authoring::TransitionDescription transition;
            transition._from = Text(Required(body, "from"));
            transition._to = Text(Required(body, "to"));
            transition._duration = Number(body, "duration", 0.15f);
            transition._has_exit_time = Boolean(body, "has_exit_time", false);
            transition._exit_time = Number(body, "exit_time", 1.0f);
            if (body.contains("conditions"))
            {
                for (const auto &item : Items(Required(body, "conditions")))
                {
                    const Body &condition = Object(item);
                    Fields(condition, {"parameter", "op", "value"});
                    Authoring::ConditionDescription value;
                    value._parameter = Text(Required(condition, "parameter"));
                    value._op = static_cast<EAnimationConditionOp>(Enum(Required(condition, "op"), kOperators));
                    const auto parameter = std::find_if(parameters.begin(), parameters.end(),
                        [&](const auto &entry) { return entry._name == value._parameter; });
                    if (parameter == parameters.end())
                        throw InvalidInput("condition.parameter", "Unknown condition parameter.");
                    if (parameter->_type == EAnimationParameterType::kTrigger)
                    {
                        if (condition.contains("value"))
                            throw InvalidInput("condition.value", "Trigger conditions have no value; use op=triggered.");
                    }
                    else if (parameter->_type == EAnimationParameterType::kBool)
                    {
                        if (!Required(condition, "value").IsBool())
                            throw InvalidInput("condition.value", "Bool condition requires boolean value.");
                        value._bool_value = Required(condition, "value").AsBool();
                    }
                    else if (parameter->_type == EAnimationParameterType::kInt)
                    {
                        const auto &number = Required(condition, "value");
                        if (!number.IsInt() || number.AsFloat() < std::numeric_limits<i32>::min() || number.AsFloat() > std::numeric_limits<i32>::max())
                            throw InvalidInput("condition.value", "Int condition requires i32 integer.");
                        value._int_value = static_cast<i32>(number.AsInt());
                    }
                    else
                        value._float_value = Number(Required(condition, "value"));
                    transition._conditions.push_back(std::move(value));
                }
            }
            return transition;
        }

        Vector<AnimationEvent> Events(const Value &value)
        {
            Vector<AnimationEvent> events;
            for (const auto &item : Items(value))
            {
                const Body &event = Object(item);
                Fields(event, {"time", "name", "event_id", "kind"});
                AnimationEvent result;
                result._time = Number(Required(event, "time"));
                if (event.contains("name") == event.contains("event_id"))
                    throw InvalidInput("event", "Supply exactly one of name or stable event_id.");
                if (event.contains("name"))
                {
                    const String name = Text(Required(event, "name"));
                    if (name.empty())
                        throw InvalidInput("event.name", "Event name cannot be empty.");
                    result._event_id = AnimationEventNameHash(name);
                }
                else
                {
                    const u64 id = Unsigned(Required(event, "event_id"));
                    if (id > std::numeric_limits<u32>::max())
                        throw InvalidInput("event_id", "Event ID exceeds u32.");
                    result._event_id = static_cast<u32>(id);
                }
                const String kind = event.contains("kind") ? Text(Required(event, "kind")) : "cosmetic";
                if (kind != "gameplay" && kind != "cosmetic")
                    throw InvalidInput("event.kind", "Expected gameplay or cosmetic.");
                result._kind = kind == "gameplay" ? EAnimationEventKind::kGameplay : EAnimationEventKind::kCosmetic;
                events.push_back(result);
            }
            return events;
        }
        Authoring::Result Build(const String &kind, const Body &body, Ref<Ailu::Object> &out)
        {
            auto resolve = Resolver();
            if (kind == "animation_clip")
            {
                Fields(body, {"sprites", "fps", "events"});
                Authoring::SpriteClipDescription description;
                description._fps = Number(Required(body, "fps"));
                for (const auto &sprite : Items(Required(body, "sprites")))
                    description._sprites.push_back(Identity(sprite));
                if (body.contains("events"))
                    description._events = Events(Required(body, "events"));
                Ref<AnimationClip> candidate;
                auto result = Authoring::BuildSpriteClip(description, resolve, candidate);
                out = std::move(candidate);
                return result;
            }
            if (kind == "animation_controller")
            {
                Fields(body, {"parameters", "states", "transitions", "entry"});
                Authoring::ControllerDescription description;
                description._entry = Text(Required(body, "entry"));
                for (const auto &item : Items(Required(body, "parameters")))
                    description._parameters.push_back(Parameter(Object(item)));
                for (const auto &item : Items(Required(body, "states")))
                    description._states.push_back(State(Object(item)));
                for (const auto &item : Items(Required(body, "transitions")))
                    description._transitions.push_back(Transition(Object(item), description._parameters));
                Ref<AnimationControllerAsset> candidate;
                auto result = Authoring::BuildController(description, resolve, candidate);
                out = std::move(candidate);
                return result;
            }
            if (kind == "blend_space")
            {
                Fields(body, {"dimensions", "x_range", "y_range", "samples"});
                Authoring::BlendSpaceDescription description;
                const u64 dimensions = Unsigned(Required(body, "dimensions"));
                if (dimensions != 1u && dimensions != 2u)
                    throw InvalidInput("dimensions", "Existing BlendSpace supports 1D and 2D.");
                description._is_2d = dimensions == 2u;
                description._x_range = Pair(Required(body, "x_range"));
                if (description._is_2d)
                    description._y_range = Pair(Required(body, "y_range"));
                else if (body.contains("y_range"))
                    throw InvalidInput("y_range", "1D blend has no authored y range.");
                for (const auto &item : Items(Required(body, "samples")))
                {
                    const Body &sample = Object(item);
                    Fields(sample, {"clip", "position"});
                    description._samples.push_back({Identity(Required(sample, "clip")), Pair(Required(sample, "position"))});
                }
                Ref<BlendSpaceAsset> candidate;
                auto result = Authoring::BuildBlendSpace(description, resolve, candidate);
                out = std::move(candidate);
                return result;
            }
            throw InvalidInput("kind", "Expected animation_clip, animation_controller or blend_space.");
        }

        Value EventValues(const AnimationClip &clip)
        {
            Array events;
            for (const auto &event : clip.Events())
                events.emplace_back(Value(Body{{"time", Value(event._time)}, {"event_id", Value(event._event_id)},
                    {"kind", Value(event._kind == EAnimationEventKind::kGameplay ? "gameplay" : "cosmetic")}}));
            return Value(std::move(events));
        }

        Value MotionValue(const Authoring::MotionDescription &motion)
        {
            Body body{{"kind", Value(motion._type == EAnimationMotionType::kClip ? "clip" : "blend_space")}, {"asset", Value(motion._asset.ToString())}};
            if (!motion._parameter.empty())
                body.emplace("parameter", Value(motion._parameter));
            if (!motion._parameter_y.empty())
                body.emplace("parameter_y", Value(motion._parameter_y));
            return Value(std::move(body));
        }

        Body Description(const Ailu::Object &object, String &kind)
        {
            if (const auto *clip = dynamic_cast<const AnimationClip *>(&object))
            {
                kind = "animation_clip";
                Array sprites;
                for (const auto &frame : clip->SpriteTrack().Frames())
                    sprites.emplace_back(Value(frame._sprite.ToString()));
                return {{"sprites", Value(std::move(sprites))}, {"fps", Value(clip->FrameRate())}, {"events", EventValues(*clip)}};
            }
            if (const auto *blend = dynamic_cast<const BlendSpaceAsset *>(&object))
            {
                kind = "blend_space";
                Array samples;
                for (const auto &sample : blend->Samples())
                    samples.emplace_back(Value(Body{{"clip", Value(sample._clip.ToString())},
                        {"position", Value(Array{Value(sample._position.x), Value(sample._position.y)})}}));
                Body body{{"dimensions", Value(blend->Is2D() ? 2u : 1u)},
                    {"x_range", Value(Array{Value(blend->XRange().x), Value(blend->XRange().y)})}, {"samples", Value(std::move(samples))}};
                if (blend->Is2D())
                    body.emplace("y_range", Value(Array{Value(blend->YRange().x), Value(blend->YRange().y)}));
                return body;
            }
            const auto *controller = dynamic_cast<const AnimationControllerAsset *>(&object);
            if (controller == nullptr)
                throw InvalidInput("asset", "Expected registered animation asset.");
            kind = "animation_controller";
            Authoring::ControllerDescription description;
            if (!Authoring::ReadController(*controller, description).Succeeded())
                throw InvalidInput("asset", "Controller indices are invalid; inspect validation diagnostics first.");
            Array parameters, states, transitions;
            for (const auto &parameter : description._parameters)
            {
                if (parameter._type > EAnimationParameterType::kTrigger)
                    throw InvalidInput("parameters.type", "Unknown persisted parameter type.");
                parameters.emplace_back(Value(Body{{"name", Value(parameter._name)}, {"type", Value(kParameterTypes[static_cast<size_t>(parameter._type)])}}));
            }
            for (const auto &state : description._states)
                states.emplace_back(Value(Body{{"name", Value(state._name)}, {"motion", MotionValue(state._motion)},
                    {"speed", Value(state._speed)}, {"loop", Value(state._loop)}}));
            for (const auto &transition : description._transitions)
            {
                Array conditions;
                for (const auto &condition : transition._conditions)
                {
                    if (condition._op > EAnimationConditionOp::kTriggered)
                        throw InvalidInput("conditions.op", "Unknown persisted condition operator.");
                    Body item{{"parameter", Value(condition._parameter)}, {"op", Value(kOperators[static_cast<size_t>(condition._op)])}};
                    const auto parameter = std::find_if(description._parameters.begin(), description._parameters.end(),
                        [&](const auto &entry) { return entry._name == condition._parameter; });
                    if (parameter->_type == EAnimationParameterType::kFloat)
                        item.emplace("value", Value(condition._float_value));
                    else if (parameter->_type == EAnimationParameterType::kInt)
                        item.emplace("value", Value(condition._int_value));
                    else if (parameter->_type == EAnimationParameterType::kBool)
                        item.emplace("value", Value(condition._bool_value));
                    conditions.emplace_back(Value(std::move(item)));
                }
                transitions.emplace_back(Value(Body{{"from", Value(transition._from)}, {"to", Value(transition._to)},
                    {"conditions", Value(std::move(conditions))}, {"duration", Value(transition._duration)},
                    {"has_exit_time", Value(transition._has_exit_time)}, {"exit_time", Value(transition._exit_time)}}));
            }
            return {{"parameters", Value(std::move(parameters))}, {"states", Value(std::move(states))}, {"transitions", Value(std::move(transitions))},
                    {"entry", Value(description._entry)}};
        }

        Asset *FindAsset(const Body &arguments)
        {
            const bool by_guid = arguments.contains("asset_guid");
            if (by_guid == arguments.contains("asset_path"))
                throw InvalidInput("asset", "Supply exactly one asset_guid or asset_path.");
            auto &resources = ResourceMgr::Get();
            Asset *asset = by_guid ? resources.GetAsset(Identity(Required(arguments,
                        "asset_guid"))) : resources.GetAsset(Text(Required(arguments, "asset_path")));
            if (asset == nullptr)
                throw InvalidInput("asset", "Animation asset is not registered.");
            if (asset->_asset_type != AnimationClip::StaticType() && asset->_asset_type != AnimationControllerAsset::StaticType() &&
                asset->_asset_type != BlendSpaceAsset::StaticType())
                throw InvalidInput("asset", "Expected Clip, Controller or BlendSpace.");
            if (resources.Load(asset->_asset_path, nullptr, asset->_asset_type) == nullptr)
                throw InvalidInput("asset", "Registered animation asset could not load through its declared handler.");
            return asset;
        }

        AutomationResult InspectAsset(Asset &asset)
        {
            const auto validation = Authoring::Validate(*asset._p_obj, Resolver());
            String kind;
            Body result{{"schema_version", Value(1u)}, {"source", Value("authored")}, {"asset_guid", Value(asset.GetGuid().ToString())},
                {"asset_path", Value(asset._asset_path)}, {"revision", Value(asset.GetRevision())}, {"dirty", Value(asset.IsDirty())},
                {"snapshot_revision", Value(ResourceMgr::Get().GetOrCreateAssetHandle<Ailu::Object>(asset.GetGuid()).GetRevision())},
                {"valid", Value(validation.Succeeded())}, {"diagnostics", Diagnostics(validation)}, {"diagnostics_truncated", Value(validation._truncated)}};
            const auto *clip = asset.As<AnimationClip>();
            if (validation.Succeeded() && (clip == nullptr || clip->Size() == 0u))
                result.emplace("animation", Value(Description(*asset._p_obj, kind)));
            if (clip != nullptr)
            {
                kind = "animation_clip";
                result.emplace("track_kind", Value(clip->SpriteTrack().Empty() ? "skeleton" : "sprite"));
                result.emplace("duration_seconds", Value(clip->Duration()));
                result.emplace("skeleton_guid", Value(clip->SkeletonGuid().ToString()));
                result.emplace("track_count", Value(clip->Size()));
                result.emplace("events", EventValues(*clip));
            }
            else
                kind = asset.As<AnimationControllerAsset>() != nullptr ? "animation_controller" : "blend_space";
            result.emplace("kind", Value(kind));
            result.emplace("runtime_refresh", Value("next_play_session"));
            return AutomationResult::Ok(Value(std::move(result)));
        }

        void MainThread()
        {
            if (Application::Instance() != nullptr && !Application::IsMainThread())
                throw InvalidInput("thread", "Animation authoring requires Editor main thread.");
        }

        void RegisterSkeletonMesh()
        {
            auto &registry = ComponentDescriptorRegistry::Get();
            const String stable_type(ECS::CSkeletonMesh::StaticTypeName());
            if (registry.Find(stable_type) != nullptr)
                return;
            ComponentDescriptor descriptor;
            descriptor._stable_type = stable_type;
            descriptor._display_name = "Skeleton Mesh";
            ComponentFieldDesc field;
            field._path = "_mesh_guid";
            field._display_name = "Mesh";
            field._value_type = EAutomationValueType::kGuid;
            field._category = "Animation";
            descriptor._fields.push_back(std::move(field));
            descriptor._readers.emplace("_mesh_guid", [](const void *instance)
            {
                if (instance == nullptr)
                    return Value{};
                return Value(static_cast<const ECS::CSkeletonMesh *>(instance)->_mesh_guid.ToString());
            });
            descriptor._writers.emplace("_mesh_guid", [](void *instance, const Value &value)
            {
                if (instance == nullptr || !value.IsString())
                    return false;
                Guid guid = Guid::EmptyGuid();
                Ref<Render::SkeletonMesh> candidate;
                if (!value.AsString().empty())
                {
                    try
                    {
                        guid = Identity(value);
                    }
                    catch (const InvalidInput &)
                    {
                        return false;
                    }
                    auto &resources = ResourceMgr::Get();
                    const Asset *asset = resources.GetAsset(guid);
                    if (asset == nullptr || asset->_asset_type != Render::SkeletonMesh::StaticType())
                        return false;
                    const auto handle = resources.GetOrCreateAssetHandle<Render::SkeletonMesh>(guid);
                    const auto published = handle.Resolve();
                    if (resources.GetAssetRegistry().GetState(handle) == EAssetLoadState::kReady && published != nullptr)
                    {
                        if (published.get() != asset->_p_obj.get())
                            return false;
                        candidate = std::dynamic_pointer_cast<Render::SkeletonMesh>(asset->_p_obj);
                    }
                    else
                        candidate = resources.Load<Render::SkeletonMesh>(guid);
                    asset = resources.GetAsset(guid);
                    if (candidate == nullptr || asset == nullptr || asset->_asset_type != Render::SkeletonMesh::StaticType() ||
                        candidate.get() != asset->_p_obj.get() || handle.Resolve().get() != candidate.get() ||
                        resources.GetAssetRegistry().GetState(handle) != EAssetLoadState::kReady)
                        return false;
                }
                auto &component = *static_cast<ECS::CSkeletonMesh *>(instance);
                component._mesh_guid = std::move(guid);
                component._p_mesh = std::move(candidate);
                return true;
            });
            ComponentFieldDesc materials_field;
            materials_field._path = "_material_guids";
            materials_field._display_name = "Materials";
            materials_field._value_type = EAutomationValueType::kArray;
            materials_field._category = "Animation";
            descriptor._fields.push_back(std::move(materials_field));
            descriptor._readers.emplace("_material_guids", [](const void *instance)
            {
                if (instance == nullptr)
                    return Value{};
                Array values;
                const auto &guids = static_cast<const ECS::CSkeletonMesh *>(instance)->_material_guids;
                values.reserve(guids.size());
                for (const auto &guid : guids)
                {
                    values.emplace_back(Value(guid.ToString()));
                }
                return Value(std::move(values));
            });
            descriptor._writers.emplace("_material_guids", [](void *instance, const Value &value)
            {
                constexpr size_t kMaxMaterialSlots = 64u;
                if (instance == nullptr || !value.IsArray() || value.AsArray().size() > kMaxMaterialSlots)
                    return false;
                Vector<Guid> guids;
                Vector<Ref<Render::Material>> materials;
                guids.reserve(value.AsArray().size());
                materials.reserve(value.AsArray().size());
                auto &resources = ResourceMgr::Get();
                for (const auto &item : value.AsArray())
                {
                    if (!item.IsString())
                        return false;
                    Guid guid = Guid::EmptyGuid();
                    Ref<Render::Material> candidate;
                    if (!item.AsString().empty())
                    {
                        try
                        {
                            guid = Identity(item);
                        }
                        catch (const InvalidInput &)
                        {
                            return false;
                        }
                        const Asset *asset = resources.GetAsset(guid);
                        if (asset == nullptr || asset->_asset_type != Render::Material::StaticType())
                            return false;
                        const auto handle = resources.GetOrCreateAssetHandle<Render::Material>(guid);
                        const auto published = handle.Resolve();
                        if (resources.GetAssetRegistry().GetState(handle) == EAssetLoadState::kReady && published != nullptr)
                        {
                            if (published.get() != asset->_p_obj.get())
                                return false;
                            candidate = std::dynamic_pointer_cast<Render::Material>(asset->_p_obj);
                        }
                        else
                            candidate = resources.Load<Render::Material>(guid);
                        asset = resources.GetAsset(guid);
                        if (candidate == nullptr || asset == nullptr || asset->_asset_type != Render::Material::StaticType() ||
                            candidate.get() != asset->_p_obj.get() || handle.Resolve().get() != candidate.get() ||
                            resources.GetAssetRegistry().GetState(handle) != EAssetLoadState::kReady)
                            return false;
                    }
                    guids.push_back(std::move(guid));
                    materials.push_back(std::move(candidate));
                }
                auto &component = *static_cast<ECS::CSkeletonMesh *>(instance);
                component._p_mats = std::move(materials);
                component._material_guids = std::move(guids);
                return true;
            });
            registry.Register(std::move(descriptor));
        }

        void RegisterAnimator()
        {
            auto &registry = ComponentDescriptorRegistry::Get();
            const String stable_type(ECS::AnimatorComponent::StaticTypeName());
            if (registry.Find(stable_type) != nullptr)
                return;
            ComponentDescriptor descriptor;
            descriptor._stable_type = stable_type;
            descriptor._display_name = "Animator";
            const auto add = [&](String path, EAutomationValueType type, ComponentFieldReader read, ComponentFieldWriter write)
            {
                ComponentFieldDesc field;
                field._path = path;
                field._display_name = path;
                field._value_type = type;
                field._category = "Animation";
                descriptor._fields.push_back(std::move(field));
                descriptor._readers.emplace(path, std::move(read));
                descriptor._writers.emplace(path, std::move(write));
            };
            const auto asset_writer = [](bool controller, void *instance, const Value &value)
            {
                try
                {
                    auto &animator = *static_cast<ECS::AnimatorComponent *>(instance);
                    Guid guid = Guid::EmptyGuid();
                    if (!value.IsString())
                        return false;
                    if (!value.AsString().empty() && value.AsString() != Guid::EmptyGuid().ToString())
                    {
                        guid = Identity(value);
                        auto asset = Resolver()(guid);
                        if (controller ? std::dynamic_pointer_cast<AnimationControllerAsset>(asset) == nullptr :
                                         std::dynamic_pointer_cast<AnimationClip>(asset) == nullptr)
                            return false;
                        if (!Authoring::Validate(*asset, Resolver()).Succeeded())
                            return false;
                    }
                    if (controller)
                        animator._controller = guid;
                    else
                        animator._clip = guid;
                    return true;
                }
                catch (const InvalidInput &)
                {
                    return false;
                }
            };
            add("_controller", EAutomationValueType::kGuid,
                [](const void *value) { return Value(static_cast<const ECS::AnimatorComponent *>(value)->_controller.ToString()); },
                [asset_writer](void *instance, const Value &value) { return asset_writer(true, instance, value); });
            add("_clip", EAutomationValueType::kGuid,
                [](const void *value) { return Value(static_cast<const ECS::AnimatorComponent *>(value)->_clip.ToString()); },
                [asset_writer](void *instance, const Value &value) { return asset_writer(false, instance, value); });
            add("_speed", EAutomationValueType::kFloat,
                [](const void *value) { return Value(static_cast<const ECS::AnimatorComponent *>(value)->_speed); },
                [](void *instance, const Value &value)
                {
                    if (!value.IsNumber() || !std::isfinite(value.AsFloat()) || value.AsFloat() < 0.0 || value.AsFloat() > std::numeric_limits<f32>::max())
                        return false;
                    static_cast<ECS::AnimatorComponent *>(instance)->_speed = static_cast<f32>(value.AsFloat());
                    return true;
                });
            add("_play_on_awake", EAutomationValueType::kBool,
                [](const void *value) { return Value(static_cast<const ECS::AnimatorComponent *>(value)->_play_on_awake); },
                [](void *instance, const Value &value)
                {
                    if (!value.IsBool())
                        return false;
                    static_cast<ECS::AnimatorComponent *>(instance)->_play_on_awake = value.AsBool();
                    return true;
                });
            registry.Register(std::move(descriptor));
        }
    }

    void AutomationAnimationService::Register(EditorAutomationRegistry &registry)
    {
        RegisterAnimator();
        RegisterSkeletonMesh();
        const auto add = [&](const char *name, EAutomationPermission permission, AutomationHandler handler, bool patch)
        {
            AutomationMethodDesc method;
            method._name = name;
            method._description = patch ? "Named animation candidate patch; explicit asset.save persists the dirty result." :
                                          "Inspect/validate authored animation structure with stable references and semantic diagnostics.";
            method._permission = permission;
            method._run_mode = patch ? EAutomationRunMode::kEdit : EAutomationRunMode::kAny;
            method._input_schema.AddParam("asset_guid", "Stable GUID (exclusive with asset_path).", EAutomationValueType::kGuid);
            method._input_schema.AddParam("asset_path", "Registered URI (exclusive with asset_guid).", EAutomationValueType::kString);
            if (StringView(name) == "animation.inspect")
            {
                method._input_schema.AddParam("entity_guid", "Runtime Animator entity (exclusive with asset identity).", EAutomationValueType::kGuid);
                method._input_schema.AddParam("scene_guid", "Required exact Scene identity for entity inspection.", EAutomationValueType::kGuid);
            }
            if (patch)
            {
                method._input_schema.AddParam("expected_revision", "Inspected edit revision.", EAutomationValueType::kInteger, true);
                method._input_schema.AddParam("expected_snapshot_revision", "Inspected published revision.", EAutomationValueType::kInteger, true);
                method._input_schema.AddParam("operations", "Ordered named operations.", EAutomationValueType::kArray, true);
            }
            registry.Register(name, std::move(method), std::move(handler));
        };
        add("animation.inspect", EAutomationPermission::kReadOnly, Inspect, false);
        add("animation.validate", EAutomationPermission::kReadOnly, [](EditorAutomationContext &context, const Body &arguments)
        {
            if (arguments.contains("entity_guid") || arguments.contains("scene_guid"))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "animation.validate accepts authored asset identity only.");
            return Inspect(context, arguments);
        }, false);
        add("animation.patch", EAutomationPermission::kDestructiveWrite, Patch, true);
        AutomationMethodDesc import_method;
        import_method._name = "animation.import";
        import_method._description =
            "Import all FBX animation takes/Skeleton; optional no-material meshes require strict empty texture-reference preflight.";
        import_method._permission = EAutomationPermission::kSafeWrite;
        import_method._run_mode = EAutomationRunMode::kEdit;
        import_method._input_schema.AddParam("project_guid", "Exact current project identity.", EAutomationValueType::kGuid, true);
        import_method._input_schema.AddParam("source_uri", "Authorized project:// FBX in an otherwise empty dedicated directory.",
                                             EAutomationValueType::kString, true);
        import_method._input_schema.AddParam("include_mesh", "Optional no-material FBX mesh import after empty texture-reference preflight.",
                                             EAutomationValueType::kBool);
        registry.Register("animation.import", std::move(import_method), Import);
        AutomationMethodDesc trim;
        trim._name = "animation.trim";
        trim._description = "Create a new native Clip from a published source interval; source unchanged, linear bracketing keys preserved.";
        trim._permission = EAutomationPermission::kSafeWrite;
        trim._run_mode = EAutomationRunMode::kEdit;
        trim._input_schema.AddParam("source_guid", "Published source AnimationClip GUID.", EAutomationValueType::kGuid, true);
        trim._input_schema.AddParam("expected_revision", "Inspected source edit revision.", EAutomationValueType::kInteger, true);
        trim._input_schema.AddParam("expected_snapshot_revision", "Inspected source published revision.", EAutomationValueType::kInteger, true);
        trim._input_schema.AddParam("start_seconds", "Inclusive source playback seconds.", EAutomationValueType::kFloat, true);
        trim._input_schema.AddParam("end_seconds", "Exclusive source playback seconds.", EAutomationValueType::kFloat, true);
        trim._input_schema.AddParam("target_uri", "Fresh writable project://*.alasset.", EAutomationValueType::kString, true);
        trim._input_schema.AddParam("loop", "Explicit new Clip loop semantic; does not inherit a Controller state.", EAutomationValueType::kBool, true);
        trim._input_schema.AddParam("event_rule", "keep_window (default) or drop.", EAutomationValueType::kString);
        registry.Register("animation.trim", std::move(trim), Trim);
    }

    AutomationResult AutomationAnimationService::Create(EditorAutomationContext &, const Body &arguments)
    {
        try
        {
            MainThread();
            Fields(arguments, {"kind", "asset_path", "animation"});
            const String kind = Text(Required(arguments, "kind"));
            Ref<Ailu::Object> candidate;
            const auto validation = Build(kind, Object(Required(arguments, "animation")), candidate);
            if (!validation.Succeeded())
                return Failure(validation);
            String uri, error;
            Path path;
            auto &resources = ResourceMgr::Get();
            if (!resources.ResolveWritableAssetPath(Text(Required(arguments, "asset_path")), uri, path, error) ||
                !uri.starts_with("project://") || !uri.ends_with(".alasset"))
                return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "Expected writable project://*.alasset: " + error);
            candidate->Name(PathUtils::ToUtf8(path.stem()));
            const auto created = resources.CreateAndSaveAsset(uri, candidate);
            if (!created._success)
                return AutomationResult::Fail(created._code, created._message);
            return InspectAsset(*created._asset);
        }
        catch (const InvalidInput &input)
        {
            return Invalid(input);
        }
    }

    AutomationResult AutomationAnimationService::Import(EditorAutomationContext &, const Body &arguments)
    {
        try
        {
            MainThread();
            Fields(arguments, {"project_guid", "source_uri", "include_mesh"});
            const bool include_mesh = Boolean(arguments, "include_mesh", false);
            if (!ProjectManager::Get().HasOpenedProject() ||
                Identity(Required(arguments, "project_guid")) != ProjectManager::Get().CurrentProject().Descriptor()._project_guid)
                return AutomationResult::Fail("project_identity_mismatch", "Import requires the exact currently opened project.");
            namespace fs = std::filesystem;
            auto &resources = ResourceMgr::Get();
            const String input = Text(Required(arguments, "source_uri"));
            String normalized;
            Path source;
            if (!input.starts_with("project://") || !ResourceMgr::TryNormalizeAssetUri(input, normalized, EAssetDomain::kProject) ||
                !ResourceMgr::TryResolveAssetUri(normalized, source, EAssetDomain::kProject) || source.extension() != L".fbx")
                return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "Expected an authorized project://*.fbx source URI.");
            std::error_code file_error;
            const Path root = fs::weakly_canonical(ProjectManager::Get().CurrentProject().AssetDirectory(), file_error);
            if (file_error || root.empty() || root == root.root_path())
                return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "Project asset directory unavailable.");
            source = fs::weakly_canonical(source, file_error);
            const Path relative = source.lexically_relative(root);
            if (file_error || relative.empty() || relative.is_absolute() || *relative.begin() == L".." ||
                source.parent_path() == root || !fs::is_regular_file(source, file_error) || file_error)
                return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "Source must be a real file in a dedicated project asset subdirectory.");
            const u64 size = fs::file_size(source, file_error);
            if (file_error || size == 0u || size > 128ull * 1024ull * 1024ull)
                return AutomationResult::Fail("import_source_invalid", "FBX source must contain1..128MiB.");
            // The existing SDK may extract embedded media beside its input. A fresh owned directory cannot overwrite existing sidecars.
            for (fs::directory_iterator iterator(source.parent_path(), file_error), end; iterator != end; iterator.increment(file_error))
            {
                if (file_error || iterator->path() != source)
                    return AutomationResult::Fail("import_destination_not_fresh", "Dedicated source directory must contain only this FBX.");
            }
            if (file_error)
                return AutomationResult::Fail("import_source_invalid", "Cannot enumerate the dedicated source directory.");
            const String prefix = ResourceMgr::GetAssetUri(source.parent_path()) + "/";
            std::unordered_set<String> before;
            for (auto iterator = resources.Begin(); iterator != resources.End(); ++iterator)
            {
                const Asset *asset = iterator->second.get();
                if (asset == nullptr)
                    continue;
                // ImportResource ends with SaveAllUnsavedAssets. Reject unrelated dirty/pending assets instead of persisting their working copies.
                if (asset->IsDirty())
                    return AutomationResult::Fail("import_dirty_assets", "Save or discard unrelated dirty assets before using the existing import pipeline.");
                if (asset->_asset_path.starts_with(prefix))
                    return AutomationResult::Fail("import_destination_not_fresh", "Import directory already owns registered assets.");
                before.insert(asset->GetGuid().ToString());
            }
            const String source_hash = Build::RuntimeSuiteReader::Sha256File(source.wstring());
            if (source_hash.size() != 64u)
                return AutomationResult::Fail("import_source_invalid", "Could not hash authorized FBX source.");
            MeshImportSetting settings;
            settings._is_copy = false;
            settings._import_flag = MeshImportSetting::kImportFlagAnimation | MeshImportSetting::kImportFlagSkeleton;
            settings._import_all_animation_stacks = true;
            List<Ref<Render::Mesh>> preflight_meshes;
            List<Ref<AnimationClip>> preflight_clips;
            Ref<SkeletonAsset> preflight_skeleton;
            u64 preflight_materials = 0u;
            if (include_mesh)
            {
                settings._import_flag |= MeshImportSetting::kImportFlagMesh;
                // The existing FBX parser disables IMP_FBX_MATERIAL/TEXTURE under these flags. It only parses path metadata;
                // inspect that metadata before ImportResource can reach embedded-material texture loading. Hold cache owners through import.
                preflight_meshes = resources.LoadExternalMesh(source, settings, preflight_clips, &preflight_skeleton);
                if (preflight_meshes.empty() || preflight_clips.empty() || preflight_skeleton == nullptr)
                    return AutomationResult::Fail("animation_import_preflight_failed", "FBX did not yield a matching Mesh/Skeleton/animation set.");
                for (const auto &mesh : preflight_meshes)
                {
                    if (mesh == nullptr)
                        return AutomationResult::Fail("animation_import_preflight_failed", "FBX produced an unavailable mesh.");
                    for (const auto &material : mesh->GetCacheMaterials())
                    {
                        ++preflight_materials;
                        for (const auto &texture : material._textures)
                        {
                            if (!texture.empty())
                                return AutomationResult::Fail("animation_import_external_texture",
                                                              "No-material mesh preflight found an external texture reference; import refused.");
                        }
                    }
                }
                if (Build::RuntimeSuiteReader::Sha256File(source.wstring()) != source_hash)
                    return AutomationResult::Fail("animation_import_source_changed", "FBX source changed during no-material mesh preflight.");
            }
            const u64 settings_hash = HashMeshImportSetting(settings);
            const auto imported = resources.ImportResource(source, source.parent_path(), settings);
            Array outputs, takes;
            Vector<Asset *> created;
            for (auto iterator = resources.Begin(); iterator != resources.End(); ++iterator)
            {
                Asset *asset = iterator->second.get();
                if (asset != nullptr && !before.contains(asset->GetGuid().ToString()))
                    created.push_back(asset);
            }
            std::sort(created.begin(), created.end(), [](const auto *left, const auto *right) { return left->_asset_path < right->_asset_path; });
            bool complete = imported != nullptr;
            for (const Asset *asset : created)
            {
                complete = complete && asset->_asset_path.starts_with(prefix) && !asset->IsDirty();
                Body item{{"asset_guid", Value(asset->GetGuid().ToString())}, {"asset_path", Value(asset->_asset_path)},
                    {"type", Value(asset->_asset_type == nullptr ? String{} : asset->_asset_type->FullName())},
                    {"revision", Value(asset->GetRevision())},
                    {"snapshot_revision", Value(resources.GetOrCreateAssetHandle<Ailu::Object>(asset->GetGuid()).GetRevision())}};
                if (const auto mesh = asset->As<Render::SkeletonMesh>(); mesh != nullptr)
                {
                    item.emplace("skeleton_guid", Value(mesh->GetSkeletonAsset().GetGuid().ToString()));
                }
                if (const auto clip = asset->As<AnimationClip>(); clip != nullptr)
                {
                    item.emplace("take", Value(clip->Name()));
                    item.emplace("duration_seconds", Value(clip->Duration()));
                    item.emplace("skeleton_guid", Value(clip->SkeletonGuid().ToString()));
                    takes.emplace_back(Value(item));
                }
                outputs.emplace_back(Value(std::move(item)));
            }
            const bool unchanged = Build::RuntimeSuiteReader::Sha256File(source.wstring()) == source_hash;
            complete = complete && HashMeshImportSetting(settings) == settings_hash;
            Body receipt{{"source_uri", Value(normalized)}, {"source_sha256", Value(source_hash)}, {"source_unchanged", Value(unchanged)},
                {"all_takes", Value(std::move(takes))}, {"outputs", Value(std::move(outputs))},
                {"selection", Value("explicit_clip_guid_and_matching_mesh_guid_required")}, {"include_mesh", Value(include_mesh)},
                {"mesh_import", Value(include_mesh ? "no_material_empty_texture_preflight" : "not_requested")},
                {"settings_hash", Value(std::to_string(settings_hash))}, {"import_flags", Value(static_cast<u32>(settings._import_flag))},
                {"material_import", Value(false)}, {"all_animation_stacks", Value(true)},
                {"preflight_mesh_count", Value(static_cast<u64>(preflight_meshes.size()))},
                {"preflight_material_count", Value(preflight_materials)},
                {"preflight_external_texture_count", Value(0u)}};
            if (!complete || !unchanged || receipt.at("all_takes").AsArray().empty())
            {
                AutomationError error = AutomationError::Make("animation_import_incomplete",
                                                              "Existing importer did not produce a complete animation take set.");
                error._details = std::move(receipt);
                error._details.emplace("rollback_claimed", Value(false));
                return AutomationResult::Fail(std::move(error));
            }
            return AutomationResult::Ok(Value(std::move(receipt)));
        }
        catch (const InvalidInput &input)
        {
            return Invalid(input);
        }
    }

    AutomationResult AutomationAnimationService::Trim(EditorAutomationContext &, const Body &arguments)
    {
        try
        {
            MainThread();
            Fields(arguments, {"source_guid", "expected_revision", "expected_snapshot_revision", "start_seconds", "end_seconds",
                "target_uri", "loop", "event_rule"});
            const Guid source_guid = Identity(Required(arguments, "source_guid"));
            auto &resources = ResourceMgr::Get();
            Asset *source_asset = resources.GetAsset(source_guid);
            const auto source = source_asset != nullptr ? source_asset->AsRef<AnimationClip>() : nullptr;
            if (source == nullptr)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "source_guid must identify a ready published AnimationClip.");
            const u64 revision = Unsigned(Required(arguments, "expected_revision"));
            const u64 snapshot = Unsigned(Required(arguments, "expected_snapshot_revision"));
            if (source_asset->GetRevision() != revision || resources.GetOrCreateAssetHandle<Ailu::Object>(source_guid).GetRevision() != snapshot)
                return AutomationResult::Fail("asset_revision_conflict", "Source Clip edit or published revision changed.");
            String uri, error;
            Path path;
            if (!resources.ResolveWritableAssetPath(Text(Required(arguments, "target_uri")), uri, path, error) ||
                !uri.starts_with("project://") || !uri.ends_with(".alasset"))
                return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "Expected fresh writable project://*.alasset: " + error);
            Authoring::ClipTrimOptions options;
            options._start_seconds = Number(Required(arguments, "start_seconds"));
            options._end_seconds = Number(Required(arguments, "end_seconds"));
            Required(arguments, "loop");
            options._loop = Boolean(arguments, "loop", false);
            const String rule = arguments.contains("event_rule") ? Text(Required(arguments, "event_rule")) : String("keep_window");
            if (rule != "keep_window" && rule != "drop")
                throw InvalidInput("event_rule", "Expected keep_window or drop.");
            options._event_rule = rule == "drop" ? Authoring::ETrimEventRule::kDrop : Authoring::ETrimEventRule::kKeepWindow;
            Ref<AnimationClip> candidate;
            Authoring::ClipTrimReport report;
            const auto validation = Authoring::TrimClip(*source, options, Resolver(), candidate, report);
            if (!validation.Succeeded())
                return Failure(validation);
            candidate->Name(PathUtils::ToUtf8(path.stem()));
            const auto created = resources.CreateAndSaveAsset(uri, candidate);
            if (!created._success)
                return AutomationResult::Fail(created._code, created._message);
            auto inspected = InspectAsset(*created._asset);
            if (!inspected._success)
                return inspected;
            Body data = inspected._data.AsObject();
            data.emplace("trim", Value(Body{{"source_guid", Value(source_guid.ToString())}, {"source_revision", Value(revision)},
                {"source_snapshot_revision", Value(snapshot)}, {"start_seconds", Value(options._start_seconds)}, {"end_seconds", Value(options._end_seconds)},
                {"duration_seconds", Value(report._duration_seconds)}, {"terminal_source_seconds", Value(report._terminal_source_seconds)},
                {"guard_key_count", Value(report._guard_key_count)}, {"output_key_count", Value(report._output_key_count)},
                {"kept_event_count", Value(report._kept_event_count)}, {"dropped_event_count", Value(report._dropped_event_count)},
                {"event_rule", Value(rule)}, {"interval", Value("inclusive_start_exclusive_end")},
                {"boundary_policy", Value("native_bracketing_keys_and_sprite_terminal_hold")}}));
            return AutomationResult::Ok(Value(std::move(data)));
        }
        catch (const InvalidInput &input)
        {
            return Invalid(input);
        }
    }

    AutomationResult AutomationAnimationService::Inspect(EditorAutomationContext &, const Body &arguments)
    {
        try
        {
            MainThread();
            if (arguments.contains("entity_guid"))
            {
                Fields(arguments, {"entity_guid", "scene_guid"});
                const auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                if (scene == nullptr || scene->AssetGuid() != Identity(Required(arguments, "scene_guid")))
                    return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Runtime inspection requires the actual active Scene identity.");
                const auto result = Snapshot(scene, {{"entity_guids", Value(Array{Required(arguments, "entity_guid")})}, {"max_items", Value(1u)}});
                if (!result._success)
                    return result;
                Body data = result._data.AsObject();
                data.emplace("scene_guid", Value(scene->AssetGuid().ToString()));
                data.emplace("scene_revision", Value(scene->EditRevision()));
                return AutomationResult::Ok(Value(std::move(data)));
            }
            Fields(arguments, {"asset_guid", "asset_path"});
            return InspectAsset(*FindAsset(arguments));
        }
        catch (const InvalidInput &input)
        {
            return Invalid(input);
        }
    }
    namespace
    {
        size_t NamedIndex(Array &items, StringView name)
        {
            size_t found = items.size();
            for (size_t index = 0u; index < items.size(); ++index)
            {
                if (Text(Required(Object(items[index]), "name")) != name)
                    continue;
                if (found != items.size())
                    throw InvalidInput("name", "Ambiguous authored name.");
                found = index;
            }
            if (found == items.size())
                throw InvalidInput("name", "Authored name not found.");
            return found;
        }

        bool HasReference(const Body &body, StringView name, bool parameter)
        {
            if (!parameter && Text(Required(body, "entry")) == name)
                return true;
            for (const auto &state : Items(Required(body, "states")))
            {
                if (!parameter)
                    continue;
                const auto &motion = Object(Required(Object(state), "motion"));
                for (const auto *axis : {"parameter", "parameter_y"})
                {
                    if (motion.contains(axis) && Text(Required(motion, axis)) == name)
                        return true;
                }
            }
            for (const auto &item : Items(Required(body, "transitions")))
            {
                const auto &transition = Object(item);
                if (!parameter && (Text(Required(transition, "from")) == name || Text(Required(transition, "to")) == name))
                    return true;
                if (parameter && transition.contains("conditions"))
                {
                    for (const auto &condition : Items(Required(transition, "conditions")))
                    {
                        if (Text(Required(Object(condition), "parameter")) == name)
                            return true;
                    }
                }
            }
            return false;
        }

        void ApplyControllerOperation(Body &body, const Body &operation, const String &op)
        {
            if (op == "rename_state" || op == "rename_parameter" || op == "remove_state" || op == "remove_parameter")
            {
                const bool parameter = op.ends_with("parameter");
                const bool rename = op.starts_with("rename");
                if (rename)
                    Fields(operation, {"op", "name", "replacement"});
                else
                    Fields(operation, {"op", "name"});
                const String name = Text(Required(operation, "name"));
                auto &items = body.at(parameter ? "parameters" : "states").Array();
                const size_t index = NamedIndex(items, name);
                if (!rename)
                {
                    if (HasReference(body, name, parameter))
                        throw InvalidInput("name", "Referenced objects must be explicitly disconnected before removal.");
                    items.erase(items.begin() + index);
                    return;
                }
                const String replacement = Text(Required(operation, "replacement"));
                if (replacement.empty() || std::any_of(items.begin(), items.end(), [&](const Value &item)
                    { return Text(Required(Object(item), "name")) == replacement; }))
                    throw InvalidInput("replacement", "Replacement name must be nonempty and unused.");
                items[index].Object()["name"] = Value(replacement);
                if (!parameter && Text(body.at("entry")) == name)
                    body["entry"] = Value(replacement);
                for (auto &state : body.at("states").Array())
                {
                    if (!parameter)
                        continue;
                    auto &motion = state.Object().at("motion").Object();
                    for (const auto *axis : {"parameter", "parameter_y"})
                    {
                        if (motion.contains(axis) && Text(motion.at(axis)) == name)
                            motion[axis] = Value(replacement);
                    }
                }
                for (auto &transition : body.at("transitions").Array())
                {
                    auto &value = transition.Object();
                    if (!parameter)
                    {
                        for (const auto *endpoint : {"from", "to"})
                        {
                            if (Text(value.at(endpoint)) == name)
                                value[endpoint] = Value(replacement);
                        }
                    }
                    else if (value.contains("conditions"))
                    {
                        for (auto &condition : value.at("conditions").Array())
                        {
                            if (Text(condition.Object().at("parameter")) == name)
                                condition.Object()["parameter"] = Value(replacement);
                        }
                    }
                }
                return;
            }
            if (op == "add_state" || op == "add_parameter" || op == "add_transition")
            {
                const char *key = op == "add_state" ? "state" : (op == "add_parameter" ? "parameter" : "transition");
                const char *collection = op == "add_state" ? "states" : (op == "add_parameter" ? "parameters" : "transitions");
                Fields(operation, {"op", key});
                // Parsed values are copied into fresh candidates below; never mutate the caller's operation object.
                body.at(collection).Array().push_back(CopyValue(Required(operation, key)));
                return;
            }
            if (op == "replace_motion")
            {
                Fields(operation, {"op", "state", "motion"});
                auto &states = body.at("states").Array();
                states[NamedIndex(states, Text(Required(operation, "state")))].Object()["motion"] = CopyValue(Required(operation, "motion"));
                return;
            }
            if (op == "set_state")
            {
                Fields(operation, {"op", "name", "speed", "loop"});
                auto &states = body.at("states").Array();
                auto &state = states[NamedIndex(states, Text(Required(operation, "name")))].Object();
                if (operation.contains("speed"))
                    state["speed"] = Value(Number(Required(operation, "speed")));
                if (operation.contains("loop"))
                    state["loop"] = Value(Boolean(operation, "loop", true));
                return;
            }
            if (op == "set_entry")
            {
                Fields(operation, {"op", "name"});
                body["entry"] = Value(Text(Required(operation, "name")));
                return;
            }
            if (op == "remove_transition" || op == "update_transition")
            {
                if (op == "remove_transition")
                    Fields(operation, {"op", "from", "to"});
                else
                    Fields(operation, {"op", "from", "to", "transition"});
                auto &transitions = body.at("transitions").Array();
                const String from = Text(Required(operation, "from"));
                const String to = Text(Required(operation, "to"));
                size_t found = transitions.size();
                for (size_t index = 0u; index < transitions.size(); ++index)
                {
                    const auto &transition = Object(transitions[index]);
                    if (Text(Required(transition, "from")) != from || Text(Required(transition, "to")) != to)
                        continue;
                    if (found != transitions.size())
                        throw InvalidInput("transition", "Multiple transitions share endpoints; selector is ambiguous.");
                    found = index;
                }
                if (found == transitions.size())
                    throw InvalidInput("transition", "Transition endpoints were not found.");
                if (op == "remove_transition")
                    transitions.erase(transitions.begin() + found);
                else
                    transitions[found] = CopyValue(Required(operation, "transition"));
                return;
            }
            throw InvalidInput("op", "Unsupported Controller patch operation.");
        }

        Vector<AssetDependency> Dependencies(const Ailu::Object &object)
        {
            Vector<AssetDependency> result;
            const auto add = [&](const Guid &guid, EAssetDependencyType type = EAssetDependencyType::kRuntime)
            {
                if (!guid.IsEmpty())
                    result.push_back({guid, type});
            };
            if (const auto *clip = dynamic_cast<const AnimationClip *>(&object))
            {
                add(clip->SkeletonGuid());
                add(clip->PreviewMeshGuid(), EAssetDependencyType::kBuild);
                for (const auto &frame : clip->SpriteTrack().Frames())
                    add(frame._sprite);
            }
            else if (const auto *controller = dynamic_cast<const AnimationControllerAsset *>(&object))
            {
                for (const auto &state : controller->States())
                    add(state._motion._asset);
            }
            else if (const auto *blend = dynamic_cast<const BlendSpaceAsset *>(&object))
            {
                for (const auto &sample : blend->Samples())
                    add(sample._clip);
            }
            return result;
        }
    }

    AutomationResult AutomationAnimationService::Patch(EditorAutomationContext &, const Body &arguments)
    {
        try
        {
            MainThread();
            Fields(arguments, {"asset_guid", "asset_path", "expected_revision", "expected_snapshot_revision", "operations"});
            Asset *asset = FindAsset(arguments);
            const u64 expected_revision = Unsigned(Required(arguments, "expected_revision"));
            const u64 snapshot_revision = Unsigned(Required(arguments, "expected_snapshot_revision"));
            auto &resources = ResourceMgr::Get();
            if (asset->GetRevision() != expected_revision ||
                resources.GetOrCreateAssetHandle<Ailu::Object>(asset->GetGuid()).GetRevision() != snapshot_revision)
                return AutomationResult::Fail("asset_revision_conflict", "Editing/published revision differs from the inspected asset.");
            if (asset->IsDirty())
                return AutomationResult::Fail("asset_conflict", "Save/discard the existing dirty editor asset before patching.");
            const auto &operations = Items(Required(arguments, "operations"));
            if (operations.empty() || operations.size() > 256u)
                throw InvalidInput("operations", "Expected 1..256 patch operations.");
            Ref<Ailu::Object> candidate;
            Authoring::Result validation;
            const auto *source_clip = asset->As<AnimationClip>();
            if (source_clip != nullptr)
            {
                auto clip = MakeRef<AnimationClip>();
                clip->CopyFrom(*source_clip);
                for (const auto &item : operations)
                {
                    const auto &operation = Object(item);
                    const String op = Text(Required(operation, "op"));
                    if (op == "set_events")
                    {
                        Fields(operation, {"op", "events"});
                        const auto events = Events(Required(operation, "events"));
                        clip->Events().clear();
                        for (const auto &event : events)
                            clip->AddEvent(event);
                    }
                    else if (source_clip->Size() != 0u)
                        throw InvalidInput("op", "Skeleton Clip M1 patch supports set_events only; import/trim belongs to M3.");
                    else if (op == "replace_frame")
                    {
                        Fields(operation, {"op", "frame", "sprite"});
                        const u64 frame = Unsigned(Required(operation, "frame"));
                        auto &frames = clip->SpriteTrack().Frames();
                        if (frame >= frames.size())
                            throw InvalidInput("frame", "Authored sprite frame is out of range.");
                        frames[static_cast<size_t>(frame)]._sprite = Identity(Required(operation, "sprite"));
                    }
                    else if (op == "set_fps")
                    {
                        Fields(operation, {"op", "fps"});
                        const f32 fps = Number(Required(operation, "fps"));
                        if (fps <= 0.0f)
                            throw InvalidInput("fps", "Expected finite positive Sprite FPS.");
                        auto &frames = clip->SpriteTrack().Frames();
                        if (frames.size() > std::numeric_limits<u32>::max())
                            throw InvalidInput("frames", "Sprite frame count exceeds the native Clip capacity.");
                        // FPS is the explicit retiming operation. Other edits retain original sparse times and opaque Clip metadata.
                        for (size_t index = 0u; index < frames.size(); ++index)
                            frames[index]._time = static_cast<f32>(index) / fps;
                        clip->FrameCount(static_cast<u32>(frames.size()));
                        clip->FrameRate(fps);
                        clip->FrameDuration(1.0f / fps);
                        clip->Duration(static_cast<f32>(frames.size()) / fps);
                        clip->StartTime(0.0f);
                        clip->EndTime(clip->Duration());
                    }
                    else
                        throw InvalidInput("op", "Unsupported Sprite Clip patch operation.");
                }
                validation = Authoring::Validate(*clip, Resolver());
                candidate = std::move(clip);
            }
            else
            {
                String kind;
                Body body = Description(*asset->_p_obj, kind);
                for (const auto &item : operations)
                {
                    const auto &operation = Object(item);
                    const String op = Text(Required(operation, "op"));
                    if (kind == "animation_controller")
                        ApplyControllerOperation(body, operation, op);
                    else if (kind == "blend_space" && (op == "add_sample" || op == "replace_sample" || op == "remove_sample"))
                    {
                        if (op == "add_sample")
                        {
                            Fields(operation, {"op", "sample"});
                            body.at("samples").Array().push_back(CopyValue(Required(operation, "sample")));
                            continue;
                        }
                        if (op == "remove_sample")
                            Fields(operation, {"op", "position"});
                        else
                            Fields(operation, {"op", "position", "sample"});
                        auto &samples = body.at("samples").Array();
                        const auto position = Pair(Required(operation, "position"));
                        const auto found = std::find_if(samples.begin(), samples.end(), [&](const Value &sample)
                            { return Pair(Required(Object(sample), "position")) == position; });
                        if (found == samples.end())
                            throw InvalidInput("position", "Blend sample position was not found.");
                        if (op == "remove_sample")
                            samples.erase(found);
                        else
                            *found = CopyValue(Required(operation, "sample"));
                    }
                    else
                        throw InvalidInput("op", "Unsupported animation patch operation.");
                }
                validation = Build(kind, body, candidate);
            }
            if (!validation.Succeeded())
                return Failure(validation);
            candidate->Name(asset->_p_obj->Name());
            String error;
            if (!resources.PublishEditedAsset(asset, candidate, expected_revision, snapshot_revision, error, Dependencies(*candidate)))
                return AutomationResult::Fail("asset_conflict", error);
            return InspectAsset(*asset);
        }
        catch (const InvalidInput &input)
        {
            return Invalid(input);
        }
    }
}


namespace Ailu::Editor
{
    namespace
    {
        const ECS::AnimationSystem *RuntimeSystem(const SceneManagement::Scene *scene)
        {
            if (scene != nullptr)
                for (const auto &system : scene->GetRegister().SystemView())
                    if (system != nullptr && system->GetSystemTypeId() == ECS::AnimationSystem::StaticSystemTypeId())
                        return static_cast<const ECS::AnimationSystem *>(system.get());
            return nullptr;
        }

        Guid RuntimeEntityGuid(const Value &value)
        {
            if (!value.IsString() || value.AsString().size() != 36u)
                throw InvalidInput("entity_guid", "Expected a complete persistent entity GUID.");
            return Identity(value);
        }

        Value RuntimeVector(const Vector3f &value)
        {
            return Value(Array{Value(value.x), Value(value.y), Value(value.z)});
        }

        Body RuntimeValue(const AnimationRuntimeSnapshot &snapshot, const Guid &guid)
        {
            Body out{{"entity_guid", Value(guid.ToString())}, {"source", Value("runtime")}, {"available", Value(snapshot._available)},
                {"reason", Value(snapshot._reason)}, {"mode", Value(snapshot._direct_clip ? "direct_clip" : "controller")},
                {"asset_guid", Value(snapshot._source.ToString())}, {"bound_asset_revision", Value(snapshot._bound_asset_revision)},
                {"current_asset_revision", Value(snapshot._current_asset_revision)}, {"stale_asset", Value(snapshot._stale_asset)},
                {"truncated", Value(snapshot._truncated)}, {"current_state", Value(snapshot._current_state)}, {"next_state", Value(snapshot._next_state)},
                {"state_seconds", Value(snapshot._state_seconds)}, {"next_state_seconds", Value(snapshot._next_state_seconds)},
                {"motion_duration_seconds", Value(snapshot._motion_duration_seconds)}, {"normalized_unwrapped", Value(snapshot._normalized_unwrapped)},
                {"exit_normalized", Value(snapshot._exit_normalized)}, {"phase", Value(snapshot._phase)}, {"loop", Value(snapshot._loop)},
                {"speed", Value(snapshot._speed)}, {"pending_commands", Value(snapshot._pending_commands)},
                {"binding_valid", Value(snapshot._binding_valid)}, {"sprite_guid", Value(snapshot._sprite.ToString())},
                {"sprite_bound", Value(snapshot._sprite_bound)}, {"observation_available", Value(snapshot._observation_available)}};
            out.emplace("transition", Value(Body{{"active", Value(snapshot._in_transition)},
                {"elapsed_seconds", Value(snapshot._transition_elapsed_seconds)}, {"duration_seconds", Value(snapshot._transition_duration_seconds)},
                {"progress", Value(snapshot._transition_progress)}}));
            out.emplace("root_motion", Value(Body{{"evaluated", Value(snapshot._root_motion_evaluated)},
                {"consumed", Value(snapshot._root_motion_consumed)}, {"applied", Value(snapshot._root_motion_applied)},
                {"mode", Value(static_cast<u32>(snapshot._root_motion_mode))}, {"translation", RuntimeVector(snapshot._root_motion._translation)},
                {"rotation", Value(Array{Value(snapshot._root_motion._rotation.x), Value(snapshot._root_motion._rotation.y),
                    Value(snapshot._root_motion._rotation.z), Value(snapshot._root_motion._rotation.w)})}}));
            Array parameters, motions, bindings, diagnostics, transitions;
            for (const auto &parameter : snapshot._parameters)
            {
                const char *type = parameter._type == EAnimationParameterType::kFloat ? "float" :
                    parameter._type == EAnimationParameterType::kInt ? "int" : parameter._type == EAnimationParameterType::kBool ? "bool" : "trigger";
                Value value = parameter._type == EAnimationParameterType::kFloat ? Value(parameter._float_value) :
                    parameter._type == EAnimationParameterType::kInt ? Value(static_cast<i64>(parameter._int_value)) : Value(parameter._bool_value);
                parameters.emplace_back(Body{{"name", Value(parameter._name)}, {"type", Value(type)}, {"value", std::move(value)}});
            }
            for (const auto &motion : snapshot._motions)
                motions.emplace_back(Body{{"clip_guid", Value(motion._sample._clip.ToString())}, {"weight", Value(motion._sample._weight)},
                    {"resolved", Value(motion._resolved)}, {"skeleton_guid", Value(motion._skeleton.ToString())},
                    {"duration_seconds", Value(motion._duration_seconds)}, {"sample_seconds", Value(motion._sample_seconds)},
                    {"evaluated_asset_revision", Value(motion._evaluated_asset_revision)}, {"current_asset_revision", Value(motion._current_asset_revision)},
                    {"normalized_unwrapped", Value(motion._normalized_unwrapped)}, {"phase", Value(motion._phase)},
                    {"loop", Value(motion._sample._loop)}, {"sprite_track", Value(motion._sprite_track)}});
            for (const auto &binding : snapshot._bindings)
                bindings.emplace_back(Body{{"skeleton_guid", Value(binding._skeleton.ToString())}, {"joint_count", Value(binding._joint_count)},
                    {"consumer_count", Value(binding._consumer_count)}, {"unbound_tracks", Value(binding._unbound_tracks)}});
            for (const auto &code : snapshot._diagnostics)
                diagnostics.emplace_back(Body{{"code", Value(code)}, {"severity", Value("warning")},
                    {"message", Value(code)}, {"target", Value(guid.ToString())}});
            if (!snapshot._available && !snapshot._reason.empty())
                diagnostics.emplace_back(Body{{"code", Value(snapshot._reason)}, {"severity", Value("error")},
                    {"message", Value(snapshot._reason)}, {"target", Value(guid.ToString())}});
            for (const auto &transition : snapshot._observation._transitions)
            {
                Array conditions;
                for (const auto &condition : transition._conditions)
                    conditions.emplace_back(Body{{"parameter", Value(condition._name)}, {"matched", Value(condition._matched)}});
                transitions.emplace_back(Body{{"from", Value(transition._from_name)}, {"to", Value(transition._to_name)},
                    {"any_state", Value(transition._any_state)}, {"selected", Value(transition._selected)},
                    {"reason", Value(transition._reason)}, {"conditions", Value(std::move(conditions))}});
            }
            out.emplace("parameters", Value(std::move(parameters)));
            out.emplace("motions", Value(std::move(motions)));
            out.emplace("bindings", Value(std::move(bindings)));
            out.emplace("diagnostics", Value(std::move(diagnostics)));
            out.emplace("transition_observation", Value(Body{{"available", Value(snapshot._observation_available)},
                {"reason", Value(snapshot._observation._reason)}, {"truncated", Value(snapshot._observation._truncated)},
                {"later_candidates_not_evaluated", Value(snapshot._observation._later_candidates_not_evaluated)},
                {"candidates", Value(std::move(transitions))}}));
            return out;
        }
    }

    AutomationResult AutomationAnimationService::Snapshot(const SceneManagement::Scene *scene, const Body &arguments)
    {
        try
        {
            MainThread();
            Fields(arguments, {"entity_guids", "max_items"});
            const auto limit_it = arguments.find("max_items");
            const u64 limit = limit_it == arguments.end() ? 64u : Unsigned(limit_it->second);
            if (limit == 0u || limit > 128u)
                throw InvalidInput("max_items", "Expected integer1..128.");
            Vector<Guid> selectors;
            const auto selected = arguments.find("entity_guids");
            if (selected != arguments.end())
            {
                if (!selected->second.IsArray() || selected->second.AsArray().size() > 128u)
                    throw InvalidInput("entity_guids", "Expected at most128 complete entity GUIDs.");
                for (const auto &value : selected->second.AsArray())
                {
                    const auto guid = RuntimeEntityGuid(value);
                    if (std::find(selectors.begin(), selectors.end(), guid) != selectors.end())
                        throw InvalidInput("entity_guids", "Duplicate entity selector.");
                    selectors.push_back(guid);
                }
            }
            Body out{{"source", Value("runtime")}, {"available", Value(scene != nullptr)}, {"reason", Value(scene == nullptr ? "not_ready" : "")}};
            Array animators, diagnostics;
            bool truncated = false;
            size_t response_bytes = 0u;
            bool response_full = false;
            const auto *system = RuntimeSystem(scene);
            out["available"] = Value(scene != nullptr && system != nullptr);
            out["reason"] = Value(scene == nullptr || system == nullptr ? "not_ready" : "");
            const auto append = [&](const Guid &guid)
            {
                if (animators.size() >= limit || response_full)
                {
                    truncated = true;
                    return;
                }
                AnimationRuntimeSnapshot snapshot;
                snapshot._reason = "animation_system_not_ready";
                const auto entity = scene->FindEntity(guid);
                if (system != nullptr)
                    snapshot = system->ReadSnapshot(scene->GetRegister(), entity);
                if (entity == ECS::kInvalidEntity || scene->IsEntityPendingDelete(entity))
                {
                    snapshot._available = false;
                    snapshot._reason = "entity_missing_or_pending_delete";
                }
                truncated = truncated || snapshot._truncated;
                Value candidate(RuntimeValue(snapshot, guid));
                const auto bytes = AutomationJson::Write(candidate).size();
                if (bytes > 256u * 1024u - response_bytes)
                {
                    response_full = true;
                    truncated = true;
                    return;
                }
                response_bytes += bytes;
                animators.push_back(std::move(candidate));
            };
            if (scene != nullptr)
            {
                if (selected != arguments.end())
                    for (const auto &guid : selectors)
                        append(guid);
                else
                    for (const auto entity : scene->EntityView())
                        if (scene->GetRegister().GetComponent<ECS::AnimatorComponent>(entity) != nullptr)
                            if (const auto *guid = scene->FindEntityGuid(entity); guid != nullptr)
                                append(*guid);
            }
            out.emplace("animators", Value(std::move(animators)));
            out.emplace("diagnostics", Value(std::move(diagnostics)));
            out.emplace("truncated", Value(truncated));
            return AutomationResult::Ok(Value(std::move(out)));
        }
        catch (const InvalidInput &input)
        {
            return Invalid(input);
        }
    }

    AutomationResult AutomationAnimationService::Assert(const SceneManagement::Scene *scene, const Body &arguments)
    {
        try
        {
            MainThread();
            Fields(arguments, {"type", "entity_guid", "state", "slot", "name", "value", "tolerance", "min", "max", "field", "clip_guid",
                "run_id", "scene_guid", "step_index", "scene_revision"});
            const String type = Text(Required(arguments, "type"));
            const Guid guid = RuntimeEntityGuid(Required(arguments, "entity_guid"));
            const auto *system = RuntimeSystem(scene);
            AnimationRuntimeSnapshot snapshot;
            snapshot._reason = "not_ready";
            if (scene != nullptr && system != nullptr)
                snapshot = system->ReadSnapshot(scene->GetRegister(), scene->FindEntity(guid));
            Body result{{"type", Value(type)}, {"entity_guid", Value(guid.ToString())}, {"passed", Value(false)},
                {"actual", Value(RuntimeValue(snapshot, guid))}, {"message", Value(snapshot._reason)}};
            if (!snapshot._available || snapshot._stale_asset || snapshot._truncated || scene->IsEntityPendingDelete(snapshot._entity))
                return AutomationResult::Ok(Value(std::move(result)));
            bool passed = false;
            const auto tolerance = [&]()
            {
                const f32 value = Number(arguments, "tolerance", 0.0f);
                if (value < 0.0f)
                    throw InvalidInput("tolerance", "Tolerance must be finite and nonnegative.");
                return value;
            };
            const auto range = [&](f32 actual)
            {
                const f32 low = Number(Required(arguments, "min"));
                const f32 high = Number(Required(arguments, "max"));
                if (low > high)
                    throw InvalidInput("min", "Range must be ordered.");
                return std::isfinite(actual) && actual >= low && actual <= high;
            };
            if (type == "animation_state")
            {
                const String slot = arguments.contains("slot") ? Text(arguments.at("slot")) : "current";
                if (slot != "current" && slot != "next")
                    throw InvalidInput("slot", "Expected current or next.");
                passed = !snapshot._direct_clip && Text(Required(arguments, "state")) == (slot == "current" ? snapshot._current_state : snapshot._next_state);
            }
            else if (type == "animation_parameter")
            {
                const String name = Text(Required(arguments, "name"));
                const Value &value = Required(arguments, "value");
                for (const auto &parameter : snapshot._parameters)
                {
                    if (parameter._name != name)
                        continue;
                    if (parameter._type == EAnimationParameterType::kFloat)
                        passed = std::abs(parameter._float_value - Number(value)) <= tolerance();
                    else if (parameter._type == EAnimationParameterType::kInt)
                    {
                        if (!value.IsInt() || arguments.contains("tolerance"))
                            throw InvalidInput("value", "Int parameter requires exact integer and no tolerance.");
                        passed = value.AsInt() == parameter._int_value;
                    }
                    else
                    {
                        if (!value.IsBool() || arguments.contains("tolerance"))
                            throw InvalidInput("value", "Bool/trigger parameter requires boolean and no tolerance.");
                        passed = value.AsBool() == parameter._bool_value;
                    }
                    break;
                }
            }
            else if (type == "animation_transition")
            {
                if (Number(Required(arguments, "min")) < 0.0f || Number(Required(arguments, "max")) > 1.0f)
                    throw InvalidInput("min", "Transition bounds must be within normalized0..1.");
                passed = snapshot._in_transition && range(snapshot._transition_progress);
            }
            else if (type == "animation_motion_weight")
            {
                const Guid clip = Identity(Required(arguments, "clip_guid"));
                f32 weight = 0.0f;
                bool found = false;
                for (const auto &motion : snapshot._motions)
                    if (motion._sample._clip == clip)
                    {
                        found = true;
                        weight += motion._sample._weight;
                    }
                passed = found && std::abs(weight - Number(Required(arguments, "value"))) <= tolerance();
            }
            else if (type == "animation_binding_valid")
                passed = snapshot._binding_valid == Boolean(arguments, "value", true);
            else if (type == "animation_time")
            {
                const String field = Text(Required(arguments, "field"));
                if (field == "state_seconds")
                    passed = range(snapshot._state_seconds);
                else if (field == "motion_duration_seconds")
                    passed = range(snapshot._motion_duration_seconds);
                else if (field == "normalized_unwrapped")
                    passed = range(snapshot._normalized_unwrapped);
                else if (field == "phase")
                    passed = range(snapshot._phase);
                else if (field == "exit_normalized")
                    passed = range(snapshot._exit_normalized);
                else
                    throw InvalidInput("field", "Unknown animation time field.");
            }
            else
                throw InvalidInput("type", "Unknown animation assertion type.");
            result["passed"] = Value(passed);
            result["expected"] = Value(CopyValue(Value(arguments)));
            result["message"] = Value(passed ? "" : "Animation predicate did not match the complete current runtime values.");
            return AutomationResult::Ok(Value(std::move(result)));
        }
        catch (const InvalidInput &input)
        {
            return Invalid(input);
        }
    }
}
