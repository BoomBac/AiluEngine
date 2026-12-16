#include "Assets/WidgetAsset.h"
#include "Assets/AssetEditor.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/GameUI.h"
#include "UI/UIFramework.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
namespace fs = std::filesystem;

namespace
{
    u32 s_checks = 0u;
    void Check(bool passed, const char *message)
    {
        std::ofstream("checks.txt", std::ios::app) << (passed ? "PASS " : "FAIL ") << message << std::endl;
        if (!passed)
        {
            throw std::runtime_error(message);
        }
        ++s_checks;
    }
    class ListPipeline final : public Render::RenderPipeline {};
    class ListApplication final : public Application
    {
    public:
        void Frame()
        {
            BeginFrame();
            PrepareRender();
            UpdateResources(1.0f / 60.0f);
            RenderFrame();
            RenderEditor();
            PresentFrame();
            EndFrame();
            WaitForPendingRenderFrame();
        }
    };
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        return 2;
    }
    const auto output = fs::absolute(argv[1]).lexically_normal();
    if ((!output.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-ui/") &&
         !output.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/") &&
         !output.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01/")) ||
        fs::exists(output))
    {
        return 2;
    }
    fs::create_directories(output / "project/Assets/Scenes");
    fs::current_path(output);
    const auto project = output / "project/List.ailuproject", config = output / "EngineConfig.json";
    std::ofstream(project) << R"({"_file_version":1,"_project_name":"List","_project_guid":"cd513a24-0a65-427f-a147-fd18e5c9ae09"})";
    std::ofstream(config) << R"({"None":0,"Default":1,"All":4294967295,"isMultiThreadRender":false,"enable_graphics_job":false})";
    LogMgr::Init();
    Application::SetEngineConfigPath(config.wstring());
    ListApplication app;
    ApplicationInitContext init;
    init._project_file_path = project.wstring();
    init._enable_audio = false;
    init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 640u;
    desc._window_height = desc._gameview_height = 360u;
    if (app.Initialize(desc, init) != 0)
    {
        LogMgr::Shutdown();
        return 3;
    }
    app.SetMultiThreadRendering(false);
    auto pipeline = MakeScope<ListPipeline>();
    Render::RenderPipeline::Register(pipeline.get());
    pipeline->SetWindowPresentation(true);
    for (auto *feature : pipeline->GetRenderer()->GetFeatures())
    {
        feature->SetActive(false);
    }
    auto camera = MakeScope<Render::Camera>(16.0f / 9.0f, 0.1f, 100.0f);
    camera->OutputSize(640u, 360u);
    Render::Camera::sCurrent = Render::Camera::sMain = camera.get();
    String failure;
    try
    {
        auto scene = MakeRef<SceneManagement::Scene>("List", false);
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
        app._is_playing_mode = true;
        auto host = MakeRef<WidgetAsset>("ListHost");
        host->SetDesignSize({640.0f, 360.0f});
        auto *container = host->Root()->AddChild<UI::VerticalBox>();
        container->Name("Items");
        container->GetSlotAs<UI::CanvasSlot>().Position({24.0f, 20.0f}).Size({300.0f, 300.0f});
        auto *spare_container = host->Root()->AddChild<UI::HorizontalBox>();
        spare_container->GetSlotAs<UI::CanvasSlot>().Position({350.0f, 20.0f}).Size({240.0f, 300.0f});
        auto source = MakeRef<WidgetAsset>("Row");
        source->SetDesignSize({300.0f, 32.0f});
        auto button = MakeRef<UI::Button>("Row");
        button->Name("RowAction");
        const Guid template_button = button->GuidValue();
        source->SetRoot(button);
        auto *service = UI::GameUIService::Get();
        const auto widget = service->CreateWidget(host, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);
        Check(widget.IsValid(), "actual runtime list host is independently instantiated");
        String error;
        const auto list = service->CreateList(widget, container->GuidValue(), source, &error);
        Check(list.IsValid() && service->IsListValid(list) && error.empty(), "empty supported container obtains an independent list identity");
        Check(!service->CreateList(widget, container->GuidValue(), source, &error).IsValid() && error == "invalid_container",
              "exclusive empty container cannot be claimed by two lists");
        Check(!service->CreateList(widget, host->Root()->GuidValue(), source, &error).IsValid(), "Canvas is rejected as a managed linear-list container");
        Check(!service->CreateList(widget, spare_container->GuidValue(), nullptr, &error).IsValid() && error == "invalid_template" &&
            service->FindElement(widget, spare_container->GuidValue())->GetChildren().empty(),
            "invalid template fails without claiming or changing the empty destination");
        auto large_template = MakeRef<WidgetAsset>("BoundedLargeRow");
        for (u32 index = 0u; index < 127u; ++index)
        {
            large_template->Root()->AddChild<UI::Text>("Cell");
        }
        const auto bounded_list = service->CreateList(widget, spare_container->GuidValue(), large_template, &error);
        Check(bounded_list.IsValid(), "a template at the exact 128-node bound is accepted");
        Vector<String> large_keys;
        for (u32 index = 0u; index < 128u; ++index)
        {
            large_keys.push_back(std::to_string(index));
        }
        Check(!service->SetListKeys(bounded_list, large_keys, &error) && error == "capacity" &&
            service->FindElement(widget, spare_container->GuidValue())->GetChildren().empty(),
            "whole Widget tree budget rejects 128 times 128 nodes before mounting any row");
        Check(service->DestroyList(bounded_list), "empty bounded list can be released after capacity failure");
        Check(service->SetListKeys(list, {"a", "b"}, &error), "first key batch mounts independent row template copies");
        const auto first = service->FindListItem(list, "a"), second = service->FindListItem(list, "b");
        const auto first_button = service->FindItemElement(first, template_button), second_button = service->FindItemElement(second, template_button);
        Check(first.IsValid() && second.IsValid() && first._root != second._root && first_button.IsValid() && second_button.IsValid() &&
            first_button._element != template_button && first_button._element != second_button._element,
            "template GUIDs remap independently and resolve within each keyed item");
        Check(service->FindItemElementByName(first, "RowAction", &error) == first_button && error.empty(), "name lookup is scoped to one actual item");
        auto first_clicks = service->GetButtonClickView(first_button);
        u32 first_calls = 0u;
        const auto first_token = first_clicks.Subscribe([&]() { ++first_calls; });
        for (u32 index = 0u; index < 3u; ++index)
        {
            app.Frame();
        }
        Check(service->FocusElement(widget, first_button._element) && service->SubmitFocused() && first_calls == 1u,
              "dynamic row Button uses the existing native focused submit and click channel");
        UI::UIElement *focused = service->GetFocusedGameElement();
        Check(service->SetListKeys(list, {"b", "a", "c"}, &error) && service->FindListItem(list, "a") == first &&
            service->FindListItem(list, "b") == second && service->GetFocusedGameElement() == focused,
            "key diff adds and reorders without replacing retained identity or focus");
        Check(service->SubmitFocused() && first_calls == 2u, "retained EventView still observes its original row after diff");
        auto *actual_container = service->FindElement(widget, container->GuidValue());
        Check(actual_container->ChildAt(0u)->GuidValue() == second._root && actual_container->ChildAt(1u)->GuidValue() == first._root,
              "actual child order follows keys through the existing MoveChild path");
        const Ref<UI::UIElement> temporarily_moved = actual_container->GetChildren()[1u];
        service->FindElement(widget, spare_container->GuidValue())->AddChild(temporarily_moved);
        Check(temporarily_moved->GetOwningWidget() == service->GetWidget(widget) && !service->IsListItemValid(first),
              "item moved outside its exact managed container is invalid even while its Widget owner is unchanged");
        actual_container->AddChild(temporarily_moved);
        actual_container->MoveChild(temporarily_moved.get(), 1u);
        Check(service->IsListItemValid(first), "restoring the exact parent and tree restores actual item membership");
        const auto stable_layout = service->GetWidget(widget)->CompletedLayout()._revision;
        Check(service->SetListKeys(list, {"b", "a", "c"}, &error) && service->GetWidget(widget)->CompletedLayout()._revision == stable_layout,
              "identical keys do not rebuild nodes or invalidate layout");
        Check(!service->SetListKeys(list, {"a", "a"}, &error) && error == "duplicate_key" &&
            service->FindListItem(list, "a") == first && actual_container->GetChildren().size() == 3u,
            "duplicate keys fail before any item or child-order mutation");
        Vector<String> excess;
        for (u32 index = 0u; index < 129u; ++index)
        {
            excess.push_back(std::to_string(index));
        }
        Check(!service->SetListKeys(list, excess, &error) && error == "capacity" && service->FindListItem(list, "a") == first,
              "capacity failure preserves retained item identity");
        button->Name("MutatedSource");
        Check(service->SetListKeys(list, {"b", "a", "c", "d"}, &error) &&
            service->FindItemElementByName(service->FindListItem(list, "d"), "RowAction").IsValid(),
            "unregistered source mutations cannot change the captured prototype used by later keys");
        Check(service->SetListKeys(list, {"b", "c", "d"}, &error) && !service->IsListItemValid(first) &&
            !service->FindItemElement(first, template_button).IsValid() && service->GetFocusedGameElement() == nullptr,
            "deleting focused item invalidates its handles and clears only its actual focus");
        Check(service->SetListKeys(list, {"a", "b"}, &error) && service->FindListItem(list, "a")._root != first._root,
              "readding an old key allocates a fresh root identity");
        const auto again = service->FindListItem(list, "a");
        const auto again_button = service->FindItemElement(again, template_button);
        auto deleting_clicks = service->GetButtonClickView(again_button);
        const auto deleting_token = deleting_clicks.Subscribe([&]() { service->SetListKeys(list, {"b"}); });
        auto guarded_deleting_clicks = service->GetGuardedButtonClickView(again_button);
        u32 stale_copied_calls = 0u;
        const auto guarded_token = guarded_deleting_clicks.Subscribe([&]() { ++stale_copied_calls; });
        Check(service->FocusElement(widget, again_button._element) && service->SubmitFocused() && !service->IsListItemValid(again),
              "actual row click callback may delete its own item without stale access");
        Check(stale_copied_calls == 0u, "later copied guarded listener is suppressed when an earlier native listener deletes the row");
        guarded_deleting_clicks.Unsubscribe(guarded_token);
        deleting_clicks.Unsubscribe(deleting_token);
        first_clicks.Unsubscribe(first_token);
        const Vector<String> boundary_keys(excess.begin(), excess.begin() + 128u);
        Check(service->SetListKeys(list, boundary_keys, &error) && actual_container->GetChildren().size() == 128u,
              "exact 128-item bound is accepted when the actual whole-tree budget fits");
        Check(service->SetListKeys(list, {}, &error) && actual_container->GetChildren().empty(), "empty batch removes rows through ordinary ownership cleanup");
        Check(service->DestroyList(list) && !service->IsListValid(list), "destroy retires independent list generation");
        const auto recreated = service->CreateList(widget, container->GuidValue(), source, &error);
        Check(recreated.IsValid() && recreated._generation != list._generation && !service->SetListKeys(list, {"stale"}),
              "reusing a container never revives an old list handle");
        Check(service->DestroyList(recreated), "fresh list releases its container before registered-template regression");
        const auto registered = AssetSystem::Get().Authoring().CreateAndSave("project://UI/RegisteredRow.alasset", source);
        Check(registered._success, "registered row template persists through its real Widget handler");
        const auto registered_list = service->CreateList(widget, container->GuidValue(), source, &error);
        Check(registered_list.IsValid() && service->SetListKeys(registered_list, {"kept"}, &error),
              "registered-template list records the actual published source identity");
        const auto kept = service->FindListItem(registered_list, "kept");
        Check(AssetSystem::Get().ReloadAsset(registered._guid) &&
            !service->SetListKeys(registered_list, {"kept", "new"}, &error) && error == "template_revision_conflict" &&
            service->FindListItem(registered_list, "kept") == kept,
            "actual template reload rejects revision-conflicting diff without changing existing rows");
        Check(service->DestroyList(registered_list), "template revision conflict does not prevent explicit list cleanup");
        const auto final_list = service->CreateList(widget, container->GuidValue(), source, &error);
        Check(final_list.IsValid(), "cleanup leaves the existing container reusable");
        Check(service->SetInputMode(widget, UI::EGameUIInputMode::kBlocking), "cancel regression establishes a real active blocking scope");
        auto first_cancel = service->GetWidgetCancelView(widget);
        auto guarded_cancel = service->GetGuardedWidgetCancelView(widget);
        u32 stale_cancel_calls = 0u;
        const auto destroy_cancel_token = first_cancel.Subscribe([&]() { service->DestroyWidget(widget); });
        const auto guarded_cancel_token = guarded_cancel.Subscribe([&]() { ++stale_cancel_calls; });
        Check(service->CancelActive() && !service->IsListValid(final_list) && stale_cancel_calls == 0u,
              "cancel callback destroys host lists while later copied guarded callbacks are suppressed");
        first_cancel.Unsubscribe(destroy_cancel_token);
        guarded_cancel.Unsubscribe(guarded_cancel_token);
        const auto retiring_widget = service->CreateWidget(host, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);
        const auto retiring_list = service->CreateList(retiring_widget, container->GuidValue(), source, &error);
        Check(retiring_list.IsValid() && service->SetListKeys(retiring_list, {"focus", "other"}, &error),
              "deferred retirement fixture owns two actual keyed Button rows");
        const auto retiring_item = service->FindListItem(retiring_list, "focus"), other_item = service->FindListItem(retiring_list, "other");
        const auto retiring_button = service->FindItemElement(retiring_item, template_button);
        const auto other_button = service->FindItemElement(other_item, template_button);
        auto *retiring_element = service->FindElement(retiring_widget, retiring_button._element);
        auto *retiring_container = service->FindElement(retiring_widget, container->GuidValue());
        auto guarded_other = service->GetGuardedButtonClickView(other_button);
        u32 after_retire_calls = 0u;
        const auto guarded_other_token = guarded_other.Subscribe([&]() { ++after_retire_calls; });
        Check(service->FocusElement(retiring_widget, retiring_button._element), "deferred retirement starts from actual item focus");
        bool retirement_accepted = false, pending_invalid = false, pending_submit = false;
        const auto retiring_focus_token = retiring_element->_on_focus_lost.Subscribe([&]()
        {
            retirement_accepted = service->DestroyList(retiring_list);
            pending_invalid = !service->IsListValid(retiring_list) && !service->IsListItemValid(other_item);
            pending_submit = service->FocusElement(retiring_widget, other_button._element) && service->SubmitFocused();
        });
        Check(!service->SetListKeys(retiring_list, {"new"}, &error) && error == "owner_lost" && retirement_accepted && pending_invalid &&
            pending_submit && after_retire_calls == 0u && retiring_container->GetChildren().empty(),
            "focus callback retirement is accepted during diff, revokes handles/channels immediately and empties old rows at the diff boundary");
        retiring_element->_on_focus_lost.Unsubscribe(retiring_focus_token);
        guarded_other.Unsubscribe(guarded_other_token);
        const auto after_retirement = service->CreateList(retiring_widget, container->GuidValue(), source, &error);
        Check(after_retirement.IsValid() && after_retirement._generation != retiring_list._generation,
              "completed deferred retirement leaves the exact container available to a fresh generation");
        Check(service->DestroyWidget(retiring_widget), "deferred retirement fixture releases its independent host");
        const auto focus_widget = service->CreateWidget(host, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);
        const auto focus_list = service->CreateList(focus_widget, container->GuidValue(), source, &error);
        Check(focus_list.IsValid() && service->SetListKeys(focus_list, {"focus"}, &error),
              "focus-callback regression creates its own actual Scene-owned list");
        const auto focus_item = service->FindListItem(focus_list, "focus");
        const auto focus_button = service->FindItemElement(focus_item, template_button);
        auto *focus_element = service->FindElement(focus_widget, focus_button._element);
        auto *focus_container = service->FindElement(focus_widget, container->GuidValue());
        Check(focus_element != nullptr && service->FocusElement(focus_widget, focus_button._element),
              "actual item focus is established before the removal diff");
        auto switched_scene = MakeRef<SceneManagement::Scene>("ListFocusSwitch", false);
        bool focus_switched_scene = false;
        const auto focus_lost_token = focus_element->_on_focus_lost.Subscribe([&]()
        {
            SceneManagement::SceneMgr::Get().OpenTemporaryScene(switched_scene);
            focus_switched_scene = SceneManagement::SceneMgr::Get().ActiveScene() == switched_scene.get();
        });
        Check(!service->SetListKeys(focus_list, {"new"}, &error) && error == "owner_lost" && focus_switched_scene &&
            service->GetWidget(focus_widget) != nullptr && !service->IsListItemValid(focus_item) &&
            focus_container->GetChildren().empty(),
            "synchronous focus-lost Scene switch retires old rows and never inserts the prepared new row without a service Tick");
        focus_element->_on_focus_lost.Unsubscribe(focus_lost_token);
        service->Tick();
        Check(service->GetWidget(focus_widget) == nullptr, "next normal service Tick retires the previous Scene's list host");
        SceneManagement::SceneMgr::Get().EnterPlayMode();
        Check(SceneManagement::SceneMgr::Get().IsPlaying() && app._is_playing_mode,
              "ExitPlay regression starts a real runtime Scene through SceneMgr");
        const auto exit_widget = service->CreateWidget(host, UI::EGameUIOwnership::kScene, UI::EGameUILayer::kHud);
        const auto exit_list = service->CreateList(exit_widget, container->GuidValue(), source, &error);
        Check(exit_list.IsValid() && service->SetListKeys(exit_list, {"exit"}, &error), "runtime Scene owns its dedicated ExitPlay list");
        const auto exit_item = service->FindListItem(exit_list, "exit");
        SceneManagement::SceneMgr::Get().ExitPlayMode();
        Check(!app._is_playing_mode && service->GetWidget(exit_widget) != nullptr && !service->IsListValid(exit_list) &&
            !service->IsListItemValid(exit_item) && !service->SetListKeys(exit_list, {"new"}, &error) && error == "invalid_handle" &&
            !service->CreateList(exit_widget, spare_container->GuidValue(), source, &error).IsValid() && error == "wrong_scene",
            "actual ExitPlay revokes Scene-owned list reads, writes and creation immediately without a service Tick");
        service->Tick();
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << failure << std::endl;
    }
    app._is_playing_mode = false;
    Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = nullptr;
    SceneManagement::SceneMgr::Get().CloseTemporaryScene();
    camera.reset();
    pipeline.reset();
    app.Finalize();
    LogMgr::Shutdown();
    std::ofstream(output / "report.json") << "{\"passed\":" << (failure.empty() ? "true" : "false") << ",\"checks\":" << s_checks << "}\n";
    return failure.empty() ? 0 : 1;
}
