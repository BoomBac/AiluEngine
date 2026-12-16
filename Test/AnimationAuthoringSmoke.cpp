#include "Animation/AnimationEvent.h"
#include "Animation/BlendSpace.h"
#include "Animation/Clip.h"
#include "Animation/AnimationControllerAsset.h"
#include "Animation/AnimationAuthoring.h"
#include "AnimationEventOrderingSmoke.h"
#include "Animation/AnimationController.h"
#include "Assets/AnimationClipArtifact.h"
#include "Assets/Documents/AnimationDocuments.h"
#include "Assets/AssetRegistry.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/2D/Sprite.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <utility>

namespace
{
    using namespace Ailu;
    using namespace Ailu::AnimationAuthoring;
    namespace fs = std::filesystem;

    u32 s_checks = 0u;
    u32 s_json_roundtrip_index = 0u;

    void Require(bool condition, const String &message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
        std::cout << "PASS " << message << '\n';
    }

    bool Near(f32 lhs, f32 rhs) { return std::abs(lhs - rhs) < 0.0001f; }

    bool HasCode(const Result &result, StringView code)
    {
        return std::any_of(result._diagnostics.begin(), result._diagnostics.end(),
                           [code](const Diagnostic &item) { return item._code == code; });
    }

    void TestRegisteredClipRelease()
    {
        AssetRegistry registry;
        const Guid guid = Guid::Generate();
        const auto handle = registry.GetOrCreateHandle<AnimationClip>(guid);
        Require(registry.QueryResident(AnimationClip::StaticType()).empty(), "isolated Registry begins without any current Clip payload");
        auto clip = MakeRef<AnimationClip>();
        clip->Name("AnimationAuthoringSmoke.RegistryLifetime");
        clip->AddEvent({0.0f, 42u, EAnimationEventKind::kGameplay});
        std::weak_ptr<AnimationClip> retired = clip;
        Require(registry.Publish(handle, clip, {}), "explicit Registry host publishes the typed Clip identity");
        clip.reset();
        Require(!retired.expired() && handle.Resolve() != nullptr, "Registry current owns the registered Clip after caller release");
        registry.Clear();
        Require(retired.expired() && !handle.IsValid() && registry.QueryResident(AnimationClip::StaticType()).empty(),
                "Registry cleanup releases its last Clip owner and HeapVector before allocator shutdown");
        registry.Clear();
        Require(registry.QueryResident(AnimationClip::StaticType()).empty(), "Registry owner cleanup is idempotent");
        clip = MakeRef<AnimationClip>();
        clip->Name("AnimationAuthoringSmoke.RegistryLifetime");
        clip->AddEvent({0.0f, 43u, EAnimationEventKind::kCosmetic});
        std::weak_ptr<AnimationClip> replacement = clip;
        const auto replacement_handle = registry.GetOrCreateHandle<AnimationClip>(guid);
        Require(registry.Publish(replacement_handle, clip, {}), "fresh Registry identity publishes a replacement Clip after cleanup");
        clip.reset();
        Require(!replacement.expired() && replacement_handle.Resolve() != nullptr, "Registry owns the new Clip under its fresh identity generation");
        registry.Clear();
        Require(replacement.expired(), "re-added Clip is released by the next explicit owner cleanup");
    }

    struct Fixture
    {
        std::map<Guid, Ref<Object>> _assets;
        Vector<Guid> _sprites;
        Vector<Guid> _clips;
        AssetResolver _resolve = [this](const Guid &guid) -> Ref<Object>
        {
            const auto found = _assets.find(guid);
            return found == _assets.end() ? nullptr : found->second;
        };

        Fixture()
        {
            for (const char *text : {"00000000-0000-0000-0000-000000000101", "00000000-0000-0000-0000-000000000102",
                                     "00000000-0000-0000-0000-000000000103"})
            {
                _sprites.emplace_back(text);
                _assets.emplace(_sprites.back(), MakeRef<Render::Sprite>("CPU sprite"));
            }
            for (const char *text : {"00000000-0000-0000-0000-000000000201", "00000000-0000-0000-0000-000000000202",
                                     "00000000-0000-0000-0000-000000000203"})
            {
                SpriteClipDescription description;
                description._sprites = _sprites;
                description._fps = _clips.size() == 2u ? 1.5f : 3.0f;
                description._events = {{0.0f, 10u, EAnimationEventKind::kCosmetic},
                                       {1.0f / 3.0f, 11u, EAnimationEventKind::kGameplay},
                                       {1.0f, 12u, EAnimationEventKind::kCosmetic}};
                Ref<AnimationClip> clip;
                Require(BuildSpriteClip(description, _resolve, clip).Succeeded(), "build three-frame Sprite Clip through authoring API");
                _clips.emplace_back(text);
                _assets.emplace(_clips.back(), std::move(clip));
            }
        }

        ControllerDescription MakeController() const
        {
            ControllerDescription description;
            description._parameters = {{"Unused", 0u, EAnimationParameterType::kBool}, {"Speed", 0u, EAnimationParameterType::kFloat},
                                       {"Attack", 0u, EAnimationParameterType::kTrigger}};
            for (size_t index = 0u; index < 3u; ++index)
            {
                StateDescription state;
                state._name = index == 0u ? "Idle" : index == 1u ? "Run" : "Attack";
                state._motion._asset = _clips[index];
                state._loop = index != 2u;
                description._states.push_back(std::move(state));
            }
            description._entry = "Idle";
            description._transitions = {{"Idle", "Run", {{"Speed", EAnimationConditionOp::kGreater, 0.1f}}, 0.0f},
                                        {"", "Attack", {{"Attack", EAnimationConditionOp::kTriggered}}, 0.0f},
                                        {"Attack", "Idle", {}, 0.0f, true, 0.5f}};
            return description;
        }
    };

    Ref<AnimationControllerAsset> TestController(Fixture &fixture)
    {
        const ControllerDescription description = fixture.MakeController();
        Ref<AnimationControllerAsset> asset;
        Require(BuildController(description, fixture._resolve, asset).Succeeded(), "build named Idle/Run/Attack Controller");
        Require(asset->EntryState() == 0u && asset->States()[1]._name == "Run" && asset->States()[2]._motion._asset == fixture._clips[2],
                "named entry, state order and motion references resolve to existing storage");
        Require(asset->Transitions()[0]._from_state == 0u && asset->Transitions()[0]._to_state == 1u &&
                    asset->States()[0]._transitions.size() == 1u && asset->AnyStateTransitions()[0] == 1u,
                "ordinary and Any State links retain authored transition order");
        const auto speed = asset->GetParameterId("Speed");
        const auto attack = asset->GetParameterId("Attack");
        AnimationController controller(asset.get());
        AnimationInstance instance;
        instance.Initialize(*asset);
        controller.Update(instance, 0.01f);
        Require(instance._current_state == 0u, "default float condition does not advance Idle");
        instance.SetFloat(speed, 0.2f);
        controller.Update(instance, 0.01f);
        Require(instance._current_state == 1u, "real float condition advances Idle to Run");
        instance.Initialize(*asset);
        instance.SetFloat(speed, 1.0f);
        instance.SetTrigger(attack);
        controller.Update(instance, 0.01f);
        Require(instance._current_state == 2u && instance._triggers[attack] == 0u,
                "real Any State precedes an earlier ordinary transition and consumes its trigger");
        instance._current_motion_duration = std::dynamic_pointer_cast<AnimationClip>(fixture._assets.at(fixture._clips[2]))->Duration();
        controller.Update(instance, 0.75f);
        Require(instance._current_state == 2u, "exit time is normalized by actual two-second motion duration");
        controller.Update(instance, 0.25f);
        Require(instance._current_state == 0u, "normalized half-duration exit transitions at one second");
        const auto evaluation = controller.Evaluate(instance);
        Require(evaluation._sample_count == 1u && evaluation._samples[0]._clip == fixture._clips[0] && Near(evaluation._samples[0]._weight, 1.0f),
                "real controller evaluation resolves the resulting Idle motion");
        ControllerDescription read_back;
        Require(ReadController(*asset, read_back).Succeeded() && read_back._entry == description._entry &&
                    read_back._transitions[1]._from.empty() && read_back._transitions[0]._conditions[0]._parameter == "Speed",
                "read adapter exposes names without private u16 indices");
        return asset;
    }

    void TestEventsAndFrames(Fixture &fixture)
    {
        const auto clip = std::dynamic_pointer_cast<AnimationClip>(fixture._assets.at(fixture._clips[0]));
        Require(Near(clip->Duration(), 1.0f) && Near(clip->FrameDuration(), 1.0f / 3.0f) && clip->FrameCount() == 3u,
                "FPS authoring produces explicit seconds and three frames");
        Require(clip->SpriteTrack().Sample(0.0f, 1.0f, false) == fixture._sprites[0] &&
                    clip->SpriteTrack().Sample(0.34f, 1.0f, false) == fixture._sprites[1] &&
                    clip->SpriteTrack().Sample(0.99f, 1.0f, false) == fixture._sprites[2], "real Sprite track samples all authored frames");
        Vector<AnimationEvent> events;
        CollectAnimationEvents(*clip, 0.0f, 1.0f / 3.0f, events, false);
        Require(events.size() == 1u && events[0]._event_id == 11u, "nonloop event interval excludes begin and includes end");
        events.clear();
        CollectAnimationEvents(*clip, 1.0f / 3.0f, 1.0f, events, false);
        Require(events.size() == 1u && events[0]._event_id == 12u, "adjacent event interval does not duplicate its shared boundary");
        events.clear();
        CollectAnimationEvents(*clip, 0.9f, 1.1f, events, true);
        Require(events.size() == 2u && events[0]._event_id == 12u && events[1]._event_id == 10u,
                "loop wrap copies end event followed by zero-time event in actual emission order");
        events.clear();
        CollectAnimationEvents(*clip, 0.4f, 0.4f, events, true);
        Require(events.empty(), "zero-time sample emits no events");
    }

    void TestBlend(Fixture &fixture)
    {
        BlendSpaceDescription description;
        description._samples = {{fixture._clips[1], {1.0f, 0.0f}}, {fixture._clips[0], {0.0f, 0.0f}}};
        Ref<BlendSpaceAsset> blend;
        Require(BuildBlendSpace(description, fixture._resolve, blend).Succeeded(), "build actual 1D BlendSpace from existing Clip references");
        AnimationEvaluation evaluation;
        blend->AddSamples(0.25f, 0.5f, 1.0f, true, evaluation, true);
        Require(evaluation._sample_count == 2u && evaluation._samples[0]._clip == fixture._clips[0] &&
                    Near(evaluation._samples[0]._weight, 0.75f) && Near(evaluation._samples[1]._weight, 0.25f) &&
                    evaluation._samples[1]._normalized_time, "real 1D interpolation yields independent 0.75/0.25 oracle weights");
        description._is_2d = true;
        description._samples = {{fixture._clips[0], {0.0f, 0.0f}}, {fixture._clips[1], {1.0f, 0.0f}}, {fixture._clips[2], {0.0f, 1.0f}}};
        Require(BuildBlendSpace(description, fixture._resolve, blend).Succeeded(), "build actual 2D inverse-distance BlendSpace");
        evaluation.Clear();
        blend->AddSamples(Vector2f(0.5f, 0.5f), 0.3f, 1.0f, false, evaluation);
        Require(evaluation._sample_count == 3u && Near(evaluation._samples[0]._weight, 1.0f / 3.0f) &&
                    Near(evaluation._samples[1]._weight, 1.0f / 3.0f) && Near(evaluation._samples[2]._weight, 1.0f / 3.0f),
                "real equidistant 2D samples use three equal inverse-distance weights");
        evaluation.Clear();
        blend->AddSamples(Vector2f(1.0f, 0.0f), 0.3f, 1.0f, false, evaluation);
        Require(evaluation._sample_count == 1u && evaluation._samples[0]._clip == fixture._clips[1] && Near(evaluation._samples[0]._weight, 1.0f),
                "2D exact-point interpolation selects its real Clip");
        const Guid blend_guid("00000000-0000-0000-0000-000000000401");
        fixture._assets.emplace(blend_guid, blend);
        auto controller_description = fixture.MakeController();
        controller_description._parameters.emplace_back("Direction", 0u, EAnimationParameterType::kFloat);
        auto &motion = controller_description._states[1]._motion;
        motion._type = EAnimationMotionType::kBlendSpace;
        motion._asset = blend_guid;
        motion._parameter = "Speed";
        motion._parameter_y = "Direction";
        Require(RenameParameter(controller_description, "Speed", "Velocity").Succeeded() &&
                    RenameParameter(controller_description, "Direction", "Heading").Succeeded() &&
                    motion._parameter == "Velocity" && motion._parameter_y == "Heading", "parameter rename preserves both named blend axes");
        Ref<AnimationControllerAsset> controller_asset;
        Require(BuildController(controller_description, fixture._resolve, controller_asset).Succeeded() &&
                    controller_asset->States()[1]._motion._parameter_index == controller_asset->GetParameterId("Velocity") &&
                    controller_asset->States()[1]._motion._parameter_y_index == controller_asset->GetParameterId("Heading"),
                "Controller resolves a real 2D BlendSpace and both renamed float axes");
        Require(!RemoveParameter(controller_description, "Heading").Succeeded(), "referenced blend axis parameter cannot be removed");
        controller_description._parameters.back()._type = EAnimationParameterType::kInt;
        Require(!BuildController(controller_description, fixture._resolve, controller_asset).Succeeded(), "integer blend axis rejects");
        description._samples.resize(2u);
        const auto degenerate = BuildBlendSpace(description, fixture._resolve, blend);
        Require(degenerate.Succeeded() && HasCode(degenerate, "degenerate_samples"), "runtime-supported two-point 2D degeneracy is an explicit warning");
        const auto before = blend;
        description._samples[1]._position = description._samples[0]._position;
        Require(!BuildBlendSpace(description, fixture._resolve, blend).Succeeded() && blend == before,
                "duplicate BlendSpace sample positions reject without replacing candidate");
        description._samples[1]._position.x = std::numeric_limits<f32>::infinity();
        Require(!BuildBlendSpace(description, fixture._resolve, blend).Succeeded(), "infinite BlendSpace position rejects");
    }

    void TestInvalid(Fixture &fixture, const Ref<AnimationControllerAsset> &original)
    {
        const auto good = fixture.MakeController();
        auto output = original;
        const auto reject = [&](ControllerDescription description, StringView label)
        {
            const auto result = BuildController(description, fixture._resolve, output);
            Require(!result.Succeeded() && output == original && original->States()[0]._name == "Idle" && original->Transitions().size() == 3u,
                    String(label) + " rejects without changing output or original");
        };
        auto invalid = good;
        invalid._entry = "Missing";
        reject(invalid, "unknown entry");
        invalid = good;
        invalid._states[1]._name = "Idle";
        reject(invalid, "duplicate state");
        invalid._states[1]._name = "";
        reject(invalid, "empty state name");
        invalid._states[1]._name = "Run\n";
        reject(invalid, "control character name");
        invalid = good;
        invalid._parameters[0]._name = "Speed";
        reject(invalid, "duplicate parameter");
        invalid = good;
        invalid._states[0]._motion._asset = fixture._sprites[0];
        reject(invalid, "wrong motion asset type");
        invalid._states[0]._motion._asset = Guid("00000000-0000-0000-0000-000000009999");
        reject(invalid, "unresolved motion identity");
        invalid = good;
        invalid._states[0]._speed = std::numeric_limits<f32>::quiet_NaN();
        reject(invalid, "NaN state speed");
        invalid = good;
        invalid._transitions[0]._duration = std::numeric_limits<f32>::infinity();
        reject(invalid, "infinite transition duration");
        invalid = good;
        invalid._transitions[0]._conditions[0]._parameter = "Missing";
        reject(invalid, "unknown condition parameter");
        invalid = good;
        invalid._transitions[1]._conditions[0]._op = EAnimationConditionOp::kGreater;
        reject(invalid, "trigger with numeric comparator");
        invalid = good;
        invalid._transitions[0]._to = "Missing";
        reject(invalid, "unknown transition endpoint");
        invalid = good;
        invalid._parameters.resize(kInvalidAnimationParameter);
        reject(invalid, "reserved u16 parameter capacity");
        invalid = good;
        invalid._states.resize(kInvalidAnimationState);
        reject(invalid, "reserved u16 state capacity");
        invalid = good;
        invalid._transitions.resize(kInvalidAnimationState);
        reject(invalid, "reserved u16 transition capacity");
        SpriteClipDescription clip_description;
        clip_description._sprites = fixture._sprites;
        Ref<AnimationClip> clip = std::dynamic_pointer_cast<AnimationClip>(fixture._assets.at(fixture._clips[0]));
        const auto before_clip = clip;
        clip_description._fps = 0.0f;
        Require(!BuildSpriteClip(clip_description, fixture._resolve, clip).Succeeded() && clip == before_clip, "zero FPS fails without changing clip output");
        clip_description._fps = 3.0f;
        clip_description._events = {{1.01f, 1u, EAnimationEventKind::kGameplay}};
        Require(!BuildSpriteClip(clip_description, fixture._resolve, clip).Succeeded() && clip == before_clip, "out-of-duration event time rejects atomically");
        clip_description._events[0]._time = std::numeric_limits<f32>::quiet_NaN();
        Require(!BuildSpriteClip(clip_description, fixture._resolve, clip).Succeeded(), "NaN event time rejects");
        clip_description._events.clear();
        clip_description._sprites[0] = fixture._clips[0];
        Require(!BuildSpriteClip(clip_description, fixture._resolve, clip).Succeeded() && clip == before_clip, "wrong Sprite reference type rejects");
        clip_description._sprites = fixture._sprites;
        clip_description._fps = std::numeric_limits<f32>::infinity();
        Require(!BuildSpriteClip(clip_description, fixture._resolve, clip).Succeeded(), "infinite FPS rejects");
        clip_description._fps = 3.0f;
        clip_description._sprites.resize(65535u, fixture._sprites[0]);
        Require(!BuildSpriteClip(clip_description, fixture._resolve, clip).Succeeded() && clip == before_clip, "Sprite frame capacity rejects atomically");
        auto corrupt = MakeRef<AnimationControllerAsset>();
        corrupt->Parameters() = original->Parameters();
        corrupt->States() = original->States();
        corrupt->Transitions() = original->Transitions();
        corrupt->AnyStateTransitions() = original->AnyStateTransitions();
        corrupt->EntryState(original->EntryState());
        corrupt->States()[0]._transitions[0] = kInvalidAnimationState;
        Require(HasCode(Validate(*corrupt, fixture._resolve), "bad_index"), "validator rejects malformed persisted transition link");
        ControllerDescription unchanged;
        unchanged._entry = "unchanged";
        Require(HasCode(ReadController(*corrupt, unchanged), "bad_index") && unchanged._entry == "unchanged",
                "Controller read rejects malformed ordered links without changing its output");
    }

    void TestPatch(Fixture &fixture)
    {
        auto description = fixture.MakeController();
        StateDescription unused;
        unused._name = "Unused";
        unused._motion._asset = fixture._clips[0];
        description._states.insert(description._states.begin(), unused);
        Require(RenameState(description, "Idle", "Stand").Succeeded() && description._entry == "Stand" &&
                    description._transitions[0]._from == "Stand" && description._transitions[2]._to == "Stand",
                "rename state preserves entry and all named transition references");
        Require(RenameParameter(description, "Speed", "Velocity").Succeeded() &&
                    description._transitions[0]._conditions[0]._parameter == "Velocity", "rename parameter preserves condition references");
        const auto before = description;
        Require(!RemoveState(description, "Stand").Succeeded() && description._states.size() == before._states.size() && description._entry == before._entry,
                "referenced state removal fails without mutating description");
        Require(!RemoveParameter(description, "Velocity").Succeeded() && description._parameters.size() == before._parameters.size(),
                "referenced parameter removal fails without mutating description");
        Require(!RenameState(description, "Stand", "Run").Succeeded() && description._entry == "Stand", "duplicate rename is atomic");
        Require(RemoveState(description, "Unused").Succeeded() && RemoveParameter(description, "Unused").Succeeded(),
                "unreferenced removal is permitted");
        Ref<AnimationControllerAsset> rebuilt;
        Require(BuildController(description, fixture._resolve, rebuilt).Succeeded() && rebuilt->EntryState() == 0u &&
                    rebuilt->States()[0]._name == "Stand" && rebuilt->States()[1]._name == "Run" &&
                    rebuilt->Transitions()[0]._conditions[0]._parameter_index == 0u && rebuilt->Transitions()[1]._conditions[0]._parameter_index == 1u &&
                    rebuilt->Transitions()[0]._from_state == 0u && rebuilt->Transitions()[2]._to_state == 0u,
                "rebuild remaps state and parameter indices after removals while preserving order");
    }

    void SaveJsonFixture(StringView name, const String &json)
    {
        const fs::path path = fs::current_path() / String(name);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(json.data(), static_cast<std::streamsize>(json.size()));
        output.flush();
        Require(output.good(), "serialized JSON evidence is retained in the authorized run cwd: " + path.filename().string());
    }

    void TestEventKindDocuments()
    {
        Require(StaticEnum<EAnimationEventKind>() != nullptr, "Animation event kind has a real reflected enum registration");
        for (const auto kind : {EAnimationEventKind::kGameplay, EAnimationEventKind::kCosmetic})
        {
            const String expected = kind == EAnimationEventKind::kGameplay ? "kGameplay" : "kCosmetic";
            AnimationEventDocument source;
            source._time = 0.25f;
            source._event_id = 47u;
            source._kind = kind;
            JsonArchive save;
            save << source;
            const String json = save.SaveToString();
            SaveJsonFixture("event-kind-" + expected + ".json", json);
            JsonArchive scalar;
            Require(scalar.LoadFromString(json), "canonical event kind JSON parses for " + expected);
            scalar.BeginObject("_kind");
            String serialized_kind;
            scalar.ReadString(serialized_kind);
            scalar.EndObject();
            Require(serialized_kind == expected, "event kind persists as canonical JSON string scalar: " + expected);
            JsonArchive load;
            Require(load.LoadFromString(json), "event kind roundtrip JSON parses for " + expected);
            AnimationEventDocument loaded;
            SerializerWrapper<AnimationEventDocument>::Deserialize(&loaded, load);
            Require(loaded._kind == kind && loaded._event_id == source._event_id && Near(loaded._time, source._time),
                    "both event kind values and event payload survive document roundtrip: " + expected);
        }
        const String missing_json = R"json({"_time":0.25,"_event_id":48})json";
        SaveJsonFixture("event-kind-missing.json", missing_json);
        JsonArchive missing_archive;
        Require(missing_archive.LoadFromString(missing_json), "legacy missing-kind document parses");
        AnimationEventDocument missing;
        SerializerWrapper<AnimationEventDocument>::Deserialize(&missing, missing_archive);
        Require(missing._kind == EAnimationEventKind::kCosmetic && missing._event_id == 48u && Near(missing._time, 0.25f),
                "missing event kind retains the existing Cosmetic default and other event fields");
        const String legacy_json = R"json({"_time":0.25,"_event_id":49,"_kind":{}})json";
        SaveJsonFixture("event-kind-legacy-empty-object.json", legacy_json);
        JsonArchive legacy_archive;
        Require(legacy_archive.LoadFromString(legacy_json), "legacy empty-object kind document is valid JSON");
        AnimationEventDocument legacy;
        SerializerWrapper<AnimationEventDocument>::Deserialize(&legacy, legacy_archive);
        Require(legacy._kind == EAnimationEventKind::kCosmetic && legacy._event_id == 49u && Near(legacy._time, 0.25f),
                "approved document-local legacy empty-object kind maps explicitly to Cosmetic without losing other fields");
        std::cout << "LEGACY_LIMITATION: empty-object kind has lost historical Gameplay information; Cosmetic compatibility cannot reconstruct it\n";
        const std::pair<const char *, const char *> invalid_kinds[] = {
            {"nonempty_object", R"json({"unexpected":true})json"}, {"unknown_string", R"json("UnknownEventKind")json"},
            {"number", "0"}, {"bool", "true"}, {"array", "[]"}, {"null", "null"}};
        for (const auto &[name, kind_json] : invalid_kinds)
        {
            const String json = R"json({"_time":0.25,"_event_id":50,"_kind":)json" + String(kind_json) + "}";
            SaveJsonFixture("event-kind-rejected-" + String(name) + ".json", json);
            JsonArchive invalid_archive;
            Require(invalid_archive.LoadFromString(json), "invalid-kind fixture independently parses as valid JSON: " + String(name));
            AnimationEventDocument invalid;
            bool rejected = false;
            try
            {
                SerializerWrapper<AnimationEventDocument>::Deserialize(&invalid, invalid_archive);
            }
            catch (const std::exception &error)
            {
                rejected = true;
                std::cout << "EVENT_KIND_REJECTION " << name << ": " << error.what() << '\n';
            }
            Require(rejected, "production event document reader rejects noncanonical kind: " + String(name));
        }
    }

    template<typename T>
    void Roundtrip(const T &source, T &destination)
    {
        JsonArchive save;
        save << source;
        const String json = save.SaveToString();
        SaveJsonFixture("roundtrip-" + std::to_string(++s_json_roundtrip_index) + ".json", json);
        JsonArchive load;
        Require(load.LoadFromString(json), "existing JsonArchive parses its real generated asset document");
        load >> destination;
    }

    void TestTransitionPriority(Fixture &fixture)
    {
        auto description = fixture.MakeController();
        description._transitions = {
            {"Idle", "Run", {{"Speed", EAnimationConditionOp::kGreater, 0.1f}}, 0.0f},
            {"", "Attack", {{"Attack", EAnimationConditionOp::kTriggered}}, 0.0f},
            {"Idle", "Attack", {{"Speed", EAnimationConditionOp::kGreater, 0.1f}}, 0.0f},
            {"", "Run", {{"Attack", EAnimationConditionOp::kTriggered}}, 0.0f},
            {"Run", "Idle", {{"Speed", EAnimationConditionOp::kLessEqual, 0.1f}}, 0.0f}};
        Ref<AnimationControllerAsset> original;
        Require(BuildController(description, fixture._resolve, original).Succeeded(), "build interleaved Controller transition priority fixture");
        original->States()[0]._transitions = {2u, 0u};
        original->AnyStateTransitions() = {3u, 1u};
        Require(Validate(*original, fixture._resolve).Succeeded(), "reverse per-state and Any State links are a valid persisted Controller");
        const auto check_winners = [&](const AnimationControllerAsset &asset, const String &phase)
        {
            for (const bool any_state : {false, true})
            {
                AnimationInstance instance;
                instance.Initialize(asset);
                instance.SetFloat(asset.GetParameterId("Speed"), 1.0f);
                if (any_state)
                    instance.SetTrigger(asset.GetParameterId("Attack"));
                AnimationController runtime(&asset);
                runtime.Update(instance, 0.01f);
                const u16 expected_state = any_state ? 1u : 2u;
                const String path = phase + (any_state ? " Any State" : " source-state");
                Require(instance._current_state == expected_state && !instance._in_transition,
                        path + " retains the first eligible linked transition, not global-array order");
                const auto evaluation = runtime.Evaluate(instance);
                Require(evaluation._sample_count == 1u && evaluation._samples[0]._clip == fixture._clips[expected_state] &&
                            Near(evaluation._samples[0]._weight, 1.0f), path + " evaluates the expected winning Clip");
                if (any_state)
                    Require(instance._triggers[asset.GetParameterId("Attack")] == 0u, path + " consumes the winning trigger");
            }
        };
        check_winners(*original, "original reversed links");

        AnimationControllerAssetDocument source;
        source._header._guid = "00000000-0000-0000-0000-000000000311";
        source._parameters = original->Parameters();
        source._states = original->States();
        source._transitions = original->Transitions();
        source._any_state_transitions = original->AnyStateTransitions();
        source._entry_state = original->EntryState();
        AnimationControllerAssetDocument loaded;
        Roundtrip(source, loaded);
        Require(loaded._states[0]._transitions == source._states[0]._transitions &&
                    loaded._any_state_transitions == source._any_state_transitions,
                "existing Controller document roundtrip preserves arbitrary valid source and Any State link priority");
        auto persisted = MakeRef<AnimationControllerAsset>();
        persisted->Parameters() = loaded._parameters;
        persisted->States() = loaded._states;
        persisted->Transitions() = loaded._transitions;
        persisted->AnyStateTransitions() = loaded._any_state_transitions;
        persisted->EntryState(loaded._entry_state);
        check_winners(*persisted, "document restored links");

        ControllerDescription edited;
        Require(ReadController(*persisted, edited).Succeeded() && edited._transitions.size() == 5u &&
                    edited._transitions[0]._from == "Idle" && edited._transitions[0]._to == "Attack" &&
                    edited._transitions[1]._from.empty() && edited._transitions[1]._to == "Run" &&
                    edited._transitions[2]._from == "Idle" && edited._transitions[2]._to == "Run" &&
                    edited._transitions[3]._from.empty() && edited._transitions[3]._to == "Attack" &&
                    edited._transitions[4]._from == "Run" && edited._transitions[4]._to == "Idle",
                "Controller read keeps cross-source slots while expressing actual ordered priorities with names");
        Require(RenameState(edited, "Idle", "Stand").Succeeded(), "rename priority fixture source and entry without changing transitions");
        edited._states[0]._speed = 1.25f;
        Ref<AnimationControllerAsset> rebuilt;
        Require(BuildController(edited, fixture._resolve, rebuilt).Succeeded() && rebuilt->States()[0]._name == "Stand" &&
                    Near(rebuilt->States()[0]._speed, 1.25f) && rebuilt->Transitions()[4]._from_state == 1u &&
                    rebuilt->Transitions()[4]._to_state == 0u,
                "named rebuild applies rename/state-speed changes while preserving the unrelated source transition slot");
        check_winners(*rebuilt, "read rename/state-edit rebuild");
        ControllerDescription repeated;
        Ref<AnimationControllerAsset> repeated_asset;
        Require(ReadController(*rebuilt, repeated).Succeeded() && BuildController(repeated, fixture._resolve, repeated_asset).Succeeded(),
                "ordered Controller read/build is repeatable");
        check_winners(*repeated_asset, "repeated named rebuild");
    }

    void TestSerialization(Fixture &fixture, const AnimationControllerAsset &controller)
    {
        TestEventKindDocuments();
        AnimationControllerAssetDocument source;
        source._header._guid = "00000000-0000-0000-0000-000000000301";
        source._parameters = controller.Parameters();
        source._states = controller.States();
        source._transitions = controller.Transitions();
        source._any_state_transitions = controller.AnyStateTransitions();
        source._entry_state = controller.EntryState();
        AnimationControllerAssetDocument loaded;
        Roundtrip(source, loaded);
        Require(loaded._header._guid == source._header._guid && loaded._states.size() == 3u && loaded._parameters.size() == 3u &&
                    loaded._states[0]._name == "Idle" && loaded._states[2]._motion._asset == fixture._clips[2] &&
                    loaded._transitions[1]._conditions[0]._op == EAnimationConditionOp::kTriggered &&
                    loaded._any_state_transitions == source._any_state_transitions,
                "Controller document preserves identity, names, motion refs and typed conditions");
        BlendSpaceAssetDocument blend_source;
        blend_source._samples = {{fixture._clips[0], {0.0f, 0.0f}}, {fixture._clips[1], {1.0f, 1.0f}}};
        blend_source._is_2d = true;
        BlendSpaceAssetDocument blend_loaded;
        Roundtrip(blend_source, blend_loaded);
        Require(blend_loaded._is_2d && blend_loaded._samples.size() == 2u && blend_loaded._samples[1]._clip == fixture._clips[1] &&
                    blend_loaded._samples[1]._position == Vector2f(1.0f, 1.0f), "BlendSpace document preserves dimensionality, points and Clip refs");
        const auto clip = std::dynamic_pointer_cast<AnimationClip>(fixture._assets.at(fixture._clips[0]));
        AnimationClipAssetDocument clip_source;
        clip_source._duration = clip->Duration();
        clip_source._frame_count = clip->FrameCount();
        clip_source._frame_rate = clip->FrameRate();
        clip_source._frame_duration = clip->FrameDuration();
        for (const auto &frame : clip->SpriteTrack().Frames())
        {
            AnimationSpriteFrameDocument item;
            item._time = frame._time;
            item._sprite = frame._sprite;
            clip_source._sprite_frames.push_back(item);
        }
        for (const auto &event : clip->Events())
        {
            AnimationEventDocument item;
            item._time = event._time;
            item._event_id = event._event_id;
            item._kind = event._kind;
            clip_source._events.push_back(item);
        }
        AnimationClipAssetDocument clip_loaded;
        Roundtrip(clip_source, clip_loaded);
        Require(clip_loaded._sprite_frames.size() == 3u, "Sprite Clip roundtrip retains exactly three frames");
        Require(clip_loaded._sprite_frames[2]._sprite == fixture._sprites[2],
                "Sprite Clip last frame GUID: actual=" + clip_loaded._sprite_frames[2]._sprite.ToString() + " expected=" + fixture._sprites[2].ToString());
        Require(clip_loaded._events.size() == 3u, "Sprite Clip roundtrip retains exactly three events");
        Require(clip_loaded._events[1]._kind == EAnimationEventKind::kGameplay,
                "Sprite Clip middle event kind: actual=" + std::to_string(static_cast<u8>(clip_loaded._events[1]._kind)) + " expected Gameplay=0");
        Require(Near(clip_loaded._duration, 1.0f), "Sprite Clip duration: actual=" + std::to_string(clip_loaded._duration) + " expected=1 second");
        Require(clip_loaded._sprite_frames.size() == 3u && clip_loaded._sprite_frames[2]._sprite == fixture._sprites[2] &&
                    clip_loaded._events.size() == 3u && clip_loaded._events[1]._kind == EAnimationEventKind::kGameplay && Near(clip_loaded._duration, 1.0f),
                "Sprite Clip document preserves frame, event and duration data");
        JsonArchive legacy_clip_save;
        legacy_clip_save << clip_source;
        String legacy_clip_json = legacy_clip_save.SaveToString();
        const String gameplay_token = "\"kGameplay\"";
        const size_t gameplay_position = legacy_clip_json.find(gameplay_token);
        Require(gameplay_position != String::npos && legacy_clip_json.find(gameplay_token, gameplay_position + gameplay_token.size()) == String::npos,
                "whole-Clip legacy fixture replaces exactly one serialized Gameplay kind scalar in memory");
        legacy_clip_json.replace(gameplay_position, gameplay_token.size(), "{}");
        SaveJsonFixture("clip-document-legacy-empty-kind.json", legacy_clip_json);
        JsonArchive legacy_clip_archive;
        Require(legacy_clip_archive.LoadFromString(legacy_clip_json), "whole-Clip legacy fixture is valid JSON");
        AnimationClipAssetDocument legacy_clip;
        legacy_clip_archive >> legacy_clip; // Object document -> real Vector<AnimationEventDocument> serializer -> document-local event reader.
        Require(legacy_clip._events.size() == 3u && legacy_clip._events[1]._kind == EAnimationEventKind::kCosmetic &&
                    legacy_clip._events[1]._event_id == clip_source._events[1]._event_id &&
                    Near(legacy_clip._events[1]._time, clip_source._events[1]._time) &&
                    legacy_clip._sprite_frames.size() == 3u && legacy_clip._sprite_frames[2]._sprite == fixture._sprites[2] &&
                    Near(legacy_clip._duration, 1.0f),
                "whole-Clip Vector reader applies legacy kind compatibility while retaining actual frame/event references and duration");
        AssetArtifactKey key;
        key._source_hash = 123u;
        key._importer_version = kAnimationClipImporterVersion;
        key._artifact_version = kAnimationClipArtifactVersion;
        AnimationClipArtifact artifact;
        Vector<u8> bytes;
        AnimationClipArtifact decoded;
        Require(BuildAnimationClipArtifact(*clip, artifact) && SerializeAnimationClipArtifact(artifact, key, bytes) &&
                    DeserializeAnimationClipArtifact(bytes, key, decoded), "existing AnimationClip artifact serializes and validates its own key");
        Require(sizeof(EAnimationEventKind) == sizeof(u8) && static_cast<u8>(EAnimationEventKind::kGameplay) == 0u &&
                    static_cast<u8>(EAnimationEventKind::kCosmetic) == 1u, "event artifact kind keeps the existing u8 wire values Gameplay=0 Cosmetic=1");
        Require(decoded._events.size() == 3u && static_cast<u8>(decoded._events[0]._kind) == 1u &&
                    static_cast<u8>(decoded._events[1]._kind) == 0u && static_cast<u8>(decoded._events[2]._kind) == 1u,
                "actual binary artifact roundtrip preserves both event kind u8 values in event order");
        const auto runtime_clip = CreateAnimationClipFromArtifact(decoded);
        Require(runtime_clip && runtime_clip->SpriteTrack().Frames().size() == 3u && runtime_clip->Events().size() == 3u &&
                    runtime_clip->SpriteTrack().Frames()[1]._sprite == fixture._sprites[1] && Validate(*runtime_clip, fixture._resolve).Succeeded(),
                "existing artifact reconstructs a valid runtime Sprite Clip");
        Require(runtime_clip->Events()[0]._kind == EAnimationEventKind::kCosmetic &&
                    runtime_clip->Events()[1]._kind == EAnimationEventKind::kGameplay && runtime_clip->Events()[2]._kind == EAnimationEventKind::kCosmetic,
                "runtime Clip reconstructed from the real binary artifact retains both event kinds");
        ++key._source_hash;
        Require(!DeserializeAnimationClipArtifact(bytes, key, decoded), "artifact rejects mismatched source identity");
    }
}

int main(int argc, char **argv)
{
    bool allocator_started = false, log_started = false;
    String failure;
    try
    {
        fs::path requested_root;
        fs::path expected_tests = L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-animation";
        bool expected_supplied = false;
        for (int index = 1; index < argc; ++index)
        {
            const StringView argument(argv[index]);
            if (argument == "--expected-tests")
            {
                if (expected_supplied || index + 1 >= argc)
                    throw std::invalid_argument("--expected-tests requires one explicit task manifest.tests path and cannot repeat");
                expected_supplied = true;
                expected_tests = argv[++index];
            }
            else if (!requested_root.empty() || argument.starts_with("--"))
                throw std::invalid_argument("usage: AnimationAuthoringSmoke <fresh-run> [--expected-tests <task-manifest.tests>]");
            else
                requested_root = argv[index];
        }
        if (requested_root.empty() || !expected_tests.is_absolute())
            throw std::invalid_argument("A run directory and absolute expected-tests root are required");
        const fs::path suite_tests = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204");
        const fs::path allowed = fs::weakly_canonical(expected_tests);
        const auto merge_suite = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01");
        const auto selected_suite = allowed.parent_path() == merge_suite ? merge_suite : suite_tests;
        const String task_name = allowed.lexically_relative(selected_suite).generic_string();
        const bool task_valid = !task_name.empty() && task_name.size() <= 40u && task_name.front() >= 'a' && task_name.front() <= 'z' &&
            std::all_of(task_name.begin(), task_name.end(), [](unsigned char value)
                { return (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') || value == '-'; });
        if (!task_valid || !fs::is_directory(allowed))
            throw std::invalid_argument("expected-tests must canonically name an existing standard suite/<single-task> test root");
        const fs::path root = fs::weakly_canonical(fs::absolute(requested_root));
        const auto relative = root.lexically_relative(allowed);
        const auto project_relative = root.lexically_relative(allowed / "project");
        const bool in_project = !project_relative.empty() && !project_relative.is_absolute() && *project_relative.begin() != "..";
        if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." || root == allowed || in_project || fs::exists(root))
            throw std::invalid_argument("Run must be fresh, strictly below expected-tests, and outside its project source tree");
        fs::create_directories(root);
        fs::current_path(root);
        std::cout << "AnimationAuthoringSmoke expected_tests=" << allowed.generic_string() << " run_root=" << root.generic_string() << '\n';
        Allocator::Init();
        allocator_started = true;
        LogMgr::Init();
        log_started = true;
        Enum::InitTypeInfo();
        Result truncated;
        for (u32 index = 0u; index < 128u; ++index)
            truncated.Warning("capacity_warning", "fixture", "Expected warning before error overflow.");
        Require(truncated.Succeeded() && truncated._diagnostics.size() == 128u, "128 retained warnings remain successful");
        truncated.Error("overflow_error", "fixture", "An error beyond diagnostic storage must still fail.");
        Require(!truncated.Succeeded() && truncated._truncated && truncated._diagnostics.size() == 128u,
                "diagnostic truncation cannot hide an error after 128 warnings");
        TestRegisteredClipRelease();
        Fixture fixture;
        Ailu::Tests::CheckAnimationEventOrdering(*std::static_pointer_cast<AnimationClip>(fixture._assets.at(fixture._clips[0])), Require);
        const auto controller = TestController(fixture);
        TestEventsAndFrames(fixture);
        TestBlend(fixture);
        TestInvalid(fixture, controller);
        TestPatch(fixture);
        TestTransitionPriority(fixture);
        TestSerialization(fixture, *controller);
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << "FAIL " << failure << '\n';
    }
    // Reflection type registrations follow the standalone process lifetime and can retain baseline allocations at shutdown.
    if (allocator_started)
        Allocator::Shutdown();
    if (log_started)
        LogMgr::Shutdown();
    std::cout << "AnimationAuthoringSmoke checks=" << s_checks << " result=" << (failure.empty() ? "PASS" : "FAIL") << '\n';
    return failure.empty() ? 0 : 1;
}
