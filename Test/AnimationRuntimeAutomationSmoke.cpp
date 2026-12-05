#include "AnimationRuntimeFixture.h"
#include "Automation/AutomationAnimationService.h"
#include "Common/Undo.h"

#include <limits>

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    using namespace Ailu::Tests::AnimationRuntimeFixture;
    using Value = AutomationValue;
    using Body = AutomationObject;
    using Array = AutomationArray;

    void Predicate(Actor &actor, Body assertion, bool expected, StringView message)
    {
        assertion.emplace("entity_guid", Value(actor._scene->GetEntityGuid(actor._entity).ToString()));
        const auto result = AutomationAnimationService::Assert(actor._scene.get(), assertion);
        Check(result._success && result._data.AsObject().at("passed").AsBool() == expected, message);
    }

    void AdapterChecks(const Assets &assets)
    {
        Actor actor(assets._controller, false);
        const Value entity(actor._scene->GetEntityGuid(actor._entity).ToString());
        auto output = AutomationAnimationService::Snapshot(nullptr, {});
        Check(output._success && !output._data.AsObject().at("available").AsBool() && output._data.AsObject().at("animators").AsArray().empty(),
            "null explicit runtime Scene never falls back to authored or global state");
        Predicate(actor, {{"type", Value("animation_state")}, {"state", Value("Idle")}}, false, "not-ready Animator cannot pass a state assertion");
        actor.Tick();
        output = AutomationAnimationService::Snapshot(actor._scene.get(), {{"entity_guids", Value(Array{entity})}, {"max_items", Value(1u)}});
        Check(output._success && output._data.AsObject().at("animators").AsArray().size() == 1u &&
            output._data.AsObject().at("animators").AsArray()[0u].AsObject().at("current_state").AsString() == "Idle",
            "explicit Scene Snapshot serializes the actual current native values");
        output = AutomationAnimationService::Snapshot(actor._scene.get(), {{"entity_guids", Value(Array{})}});
        Check(output._success && output._data.AsObject().at("animators").AsArray().empty(), "present empty whitelist selects no Animator");
        Check(!AutomationAnimationService::Snapshot(actor._scene.get(), {{"entity_guids", Value(Array{entity, entity})}})._success,
            "duplicate entity selectors are rejected");
        Check(!AutomationAnimationService::Snapshot(actor._scene.get(), {{"entity_guids", Value(Array{Value("invalid")})}})._success,
            "malformed entity selectors are rejected");
        Check(!AutomationAnimationService::Snapshot(actor._scene.get(), {{"max_items", Value(0u)}})._success &&
            !AutomationAnimationService::Snapshot(actor._scene.get(), {{"max_items", Value(129u)}})._success,
            "snapshot max_items preserves strict1..128 capacity contract");
        Predicate(actor, {{"type", Value("animation_state")}, {"state", Value("Idle")}}, true, "actual Idle predicate passes");
        Predicate(actor, {{"type", Value("animation_state")}, {"state", Value("Run")}}, false, "injected wrong state fails without changing runtime");
        Predicate(actor, {{"type", Value("animation_parameter")}, {"name", Value("Speed")}, {"value", Value(0.0f)}, {"tolerance", Value(0.001f)}},
            true, "typed float parameter predicate uses actual storage");
        auto invalid = AutomationAnimationService::Assert(actor._scene.get(), {{"type", Value("animation_parameter")}, {"entity_guid", entity},
            {"name", Value("Speed")}, {"value", Value("wrong type")}});
        Check(!invalid._success && invalid._error._code == AutomationErrors::kInvalidArgument,
            "wrong parameter expectation type returns precise invalid_argument");
        invalid = AutomationAnimationService::Assert(actor._scene.get(), {{"type", Value("animation_parameter")}, {"entity_guid", entity},
            {"name", Value("Speed")}, {"value", Value(0.0f)}, {"tolerance", Value(-1.0f)}});
        Check(!invalid._success, "negative float tolerance is rejected");
        invalid = AutomationAnimationService::Assert(actor._scene.get(), {{"type", Value("animation_parameter")}, {"entity_guid", entity},
            {"name", Value("Speed")}, {"value", Value(std::numeric_limits<f64>::quiet_NaN())}});
        Check(!invalid._success, "nonfinite expected value is rejected before comparison");
        Predicate(actor, {{"type", Value("animation_parameter")}, {"name", Value("Mode")}, {"value", Value(i64(0))}}, true,
            "integer parameter compares exactly");
        Predicate(actor, {{"type", Value("animation_parameter")}, {"name", Value("Flag")}, {"value", Value(false)}}, true,
            "boolean parameter compares exactly");
        Predicate(actor, {{"type", Value("animation_parameter")}, {"name", Value("Missing")}, {"value", Value(1.0f)}}, false,
            "missing actual parameter cannot pass");
        Predicate(actor, {{"type", Value("animation_binding_valid")}}, true, "actual Sprite binding predicate passes");
        actor._system->SetFloat(actor._entity, assets._speed, 1.0f);
        actor.Tick();
        actor.Tick(3u);
        Predicate(actor, {{"type", Value("animation_transition")}, {"min", Value(0.49f)}, {"max", Value(0.51f)}}, true,
            "transition predicate reads actual normalized midpoint");
        Predicate(actor, {{"type", Value("animation_motion_weight")}, {"clip_guid", Value(assets._run.ToString())},
            {"value", Value(0.5f)}, {"tolerance", Value(0.001f)}}, true, "motion-weight predicate reads actual evaluation samples");
        Predicate(actor, {{"type", Value("animation_time")}, {"field", Value("state_seconds")}, {"min", Value(0.08f)}, {"max", Value(0.09f)}},
            true, "time predicate uses explicit raw seconds without loop-phase substitution");
        actor.Tick(4u);
        Predicate(actor, {{"type", Value("animation_state")}, {"state", Value("Run")}}, true,
            "same replay repairs injected wrong-state expectation through real command");
        const auto other = actor._scene->AddObject("SecondAnimator");
        actor._scene->GetRegister().AddComponent<ECS::AnimatorComponent>(other)._clip = assets._idle;
        actor.Tick();
        output = AutomationAnimationService::Snapshot(actor._scene.get(), {{"max_items", Value(1u)}});
        Check(output._success && output._data.AsObject().at("truncated").AsBool() && output._data.AsObject().at("animators").AsArray().size() == 1u,
            "bounded enumeration marks omitted Animator data as truncated");
        auto large = MakeRef<AnimationControllerAsset>("AdapterLarge");
        for (u32 index = 0u; index < 129u; ++index)
            large->AddParameter("P" + std::to_string(index), EAnimationParameterType::kFloat);
        AnimationState state;
        state._name = "Idle";
        state._motion._asset = assets._idle;
        large->AddState(state);
        Actor truncated(Save("AdapterLarge", large), false);
        truncated.Tick();
        Predicate(truncated, {{"type", Value("animation_state")}, {"state", Value("Idle")}}, false,
            "even matching state cannot pass against a truncated runtime snapshot");
        Actor direct(assets._idle, true);
        direct.Tick();
        Predicate(direct, {{"type", Value("animation_state")}, {"state", Value("")}}, false, "direct Clip never passes an invented controller-state predicate");
        actor._scene->GetRegister().SetComponentEnabled<ECS::AnimatorComponent>(actor._entity, false);
        actor.Tick();
        Predicate(actor, {{"type", Value("animation_state")}, {"state", Value("Run")}}, false, "disabled stale state cannot pass an assertion");
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu::Tests::AnimationRuntimeFixture;
    std::cout << std::unitbuf;
    try
    {
        Environment environment(CheckRoot(argc, argv));
        environment.Initialize();
        {
            Assets assets;
            assets.Create();
            AdapterChecks(assets);
        }
        std::ofstream("report.json") << "{\"checks\":" << s_checks << ",\"failures\":0}";
        std::cout << "AnimationRuntimeAutomationSmoke checks=" << s_checks << " result=PASS\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "AnimationRuntimeAutomationSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
