#include "AnimationRuntimeFixture.h"
#include "Render/Mesh.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/AnimationComponents.h"
#include "Scene/Components/SpriteComponents.h"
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
        auto &registry = actor._scene->GetRegister();
        registry.SetComponentEnabled<ECS::SpriteRendererComponent>(actor._entity, false);
        Predicate(actor, {{"type", Value("animation_binding_valid")}}, false, "disabled Sprite cannot pass binding assertion between updates");
        registry.RemoveComponent<ECS::SpriteRendererComponent>(actor._entity);
        Predicate(actor, {{"type", Value("animation_binding_valid")}}, false, "removed Sprite cannot pass old binding assertion");
        registry.AddComponent<ECS::SpriteRendererComponent>(actor._entity);
        actor.Tick();
        Predicate(actor, {{"type", Value("animation_binding_valid")}}, true, "real Sprite evaluation repairs binding predicate");
        Actor skeletal(assets._skeleton_clip, true);
        auto mesh = MakeRef<Render::SkeletonMesh>("AdapterSkeleton");
        mesh->SetSkeletonAsset(assets._skeleton, assets._skeleton_object);
        auto &skeleton_registry = skeletal._scene->GetRegister();
        skeleton_registry.AddComponent<ECS::CSkeletonMesh>(skeletal._entity)._p_mesh = mesh;
        skeletal.Tick();
        Predicate(skeletal, {{"type", Value("animation_binding_valid")}}, true, "actual Skeleton binding passes before component mutation");
        skeleton_registry.SetComponentEnabled<ECS::CSkeletonMesh>(skeletal._entity, false);
        Predicate(skeletal, {{"type", Value("animation_binding_valid")}}, false, "disabled Skeleton consumer cannot borrow previous bind");
        skeleton_registry.RemoveComponent<ECS::CSkeletonMesh>(skeletal._entity);
        Predicate(skeletal, {{"type", Value("animation_binding_valid")}}, false, "removed Skeleton consumer cannot pass old binding assertion");
        skeleton_registry.AddComponent<ECS::CSkeletonMesh>(skeletal._entity)._p_mesh = MakeRef<Render::SkeletonMesh>("Replacement");
        Predicate(skeletal, {{"type", Value("animation_binding_valid")}}, false, "replacement mesh cannot borrow previous Skeleton binding");
        skeleton_registry.GetComponent<ECS::CSkeletonMesh>(skeletal._entity)->_p_mesh = mesh;
        skeletal.Tick();
        Predicate(skeletal, {{"type", Value("animation_binding_valid")}}, true, "real Skeleton evaluation repairs component binding predicate");
        Actor command_overflow(assets._controller, false);
        for (u32 index = 0u; index < 129u; ++index)
            command_overflow._system->SetFloat(command_overflow._entity, 2u, 1.0f);
        command_overflow.Tick();
        Predicate(command_overflow, {{"type", Value("animation_state")}, {"state", Value("Idle")}}, false,
            "matching state cannot PASS with dropped invalid-command diagnostics");
        Predicate(command_overflow, {{"type", Value("animation_parameter")}, {"name", Value("Mode")}, {"value", Value(i64(0))}}, false,
            "matching parameter cannot PASS with dropped invalid-command diagnostics");
        command_overflow.Tick();
        Predicate(command_overflow, {{"type", Value("animation_state")}, {"state", Value("Idle")}}, true,
            "complete next evaluation repairs diagnostic truncation predicate");
        Actor blend(assets._blend_controller, false);
        blend._system->SetFloat(blend._entity, 0u, 0.25f);
        blend.Tick();
        Predicate(blend, {{"type", Value("animation_motion_weight")}, {"clip_guid", Value(assets._run.ToString())},
            {"value", Value(0.25f)}, {"tolerance", Value(0.001f)}}, true, "original actual BlendSpace weight passes before publication");
        PublishChangedBlend(assets);
        Predicate(blend, {{"type", Value("animation_motion_weight")}, {"clip_guid", Value(assets._run.ToString())},
            {"value", Value(0.25f)}, {"tolerance", Value(0.001f)}}, false, "retained old BlendSpace weight cannot pass after same-GUID publication");
        Actor rebound(assets._blend_controller, false);
        rebound._system->SetFloat(rebound._entity, 0u, 0.25f);
        rebound.Tick();
        Predicate(rebound, {{"type", Value("animation_motion_weight")}, {"clip_guid", Value(assets._run.ToString())},
            {"value", Value(0.125f)}, {"tolerance", Value(0.001f)}}, true, "new binding repairs weight predicate using revised real BlendSpace");
        actor._system->SetFloat(actor._entity, assets._speed, 1.0f);
        actor.Tick();
        actor.Tick(3u);
        Predicate(actor, {{"type", Value("animation_transition")}, {"min", Value(0.49f)}, {"max", Value(0.51f)}}, true,
            "transition predicate reads actual normalized midpoint");
        Predicate(actor, {{"type", Value("animation_motion_weight")}, {"clip_guid", Value(assets._run.ToString())},
            {"value", Value(0.5f)}, {"tolerance", Value(0.001f)}}, true, "motion-weight predicate reads actual evaluation samples");
        Predicate(actor, {{"type", Value("animation_time")}, {"field", Value("state_seconds")}, {"min", Value(0.099f)}, {"max", Value(0.101f)}},
            true, "time predicate matches independent six-tick raw seconds including real Sprite repair tick");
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
