#pragma once

#include "Automation/AutomationCommand.h"
#include "Scene/Components/VfxComponents.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/KeyCode.h"
#include "Inspector/ComponentEditors/VfxComponentEditor.h"
#include "Project/ProjectManager.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"

#include <filesystem>
#include <stdexcept>

namespace Ailu::Tests::VfxComponentEditorSmoke
{
    // Dedicated private Editor fixture only. Uses real controls/focus and synthetic UIEvent dispatch;
    // this does not claim Win32 input acceptance. Scene revisions advance normally and are never restored.
    inline Vector<String> Run()
    {
        using namespace Editor;
        auto require = [](bool condition, const char *message)
        {
            if (!condition)
            {
                throw std::runtime_error(String("VfxComponentEditorSmoke: ") + message);
            }
        };
        auto *manager = UI::UIManager::Get();
        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        require(Application::IsMainThread() && manager && scene && Application::Get().GetWindowPtr(), "initialized owner-thread Editor is required");
        require(ProjectManager::Get().HasOpenedProject(), "a private fixture project must be open");
        const auto project = std::filesystem::weakly_canonical(ProjectManager::Get().CurrentProject().RootDirectory());
        const auto allowed = std::filesystem::weakly_canonical(L"F:/AiluEngine/TestArtifacts/VFX/M4-20261207");
        const auto relative = project.lexically_relative(allowed);
        const auto m0_fixture = std::filesystem::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m0/editor-lifecycle/project");
        const auto m1_fixture = std::filesystem::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m1/editor-lifecycle/project");
        const auto m2_fixture = std::filesystem::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m2/editor-lifecycle/project");
        const auto m2_followup_fixture = std::filesystem::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m2/editor-lifecycle-followup/project");
        const bool m4_fixture = !relative.empty() && !relative.is_absolute() && *relative.begin() != L"..";
        require(project.filename() == L"project" && (m4_fixture || project == m0_fixture || project == m1_fixture || project == m2_fixture || project == m2_followup_fixture),
                "only the dedicated M4 or GPU VFX M0/M1/M2 artifact project may be mutated");
        auto &history = EditorCommandManager::Get();
        require(history.UndoCount() == 0u && history.RedoCount() == 0u, "test must own an initially empty shared command history");
        require(manager->GetPopupWidget() == nullptr, "test must not dismiss a preexisting popup");

        struct Fixture
        {
            SceneManagement::Scene *_scene;
            UI::UIManager *_manager;
            UI::UIElement *_previous_focus;
            ECS::Entity _entity = ECS::kInvalidEntity;
            Ref<UI::Widget> _widget;
            Scope<VfxComponentEditor> _editor;
            bool _released = false;
            bool Release()
            {
                if (_released)
                {
                    return true;
                }
                _editor.reset(); // Close owner popups while the widget still owns every control.
                _manager->ClearFocus();
                if (_widget)
                {
                    _manager->UnRegisterWidget(_widget.get());
                    _widget->Destory();
                }
                bool removed = true;
                if (_entity != ECS::kInvalidEntity && _scene->IsValidEntity(_entity))
                {
                    auto &registry = _scene->GetRegister();
                    if (registry.HasComponent<ECS::VfxComponent>(_entity))
                    {
                        registry.RemoveComponent<ECS::VfxComponent>(_entity);
                    }
                    removed = _scene->DiscardUnpublishedEntity(_entity);
                }
                EditorCommandManager::Get().Clear();
                if (_previous_focus && ObjectRegister::Get().Alive(_previous_focus))
                {
                    _manager->SetFocus(_previous_focus);
                }
                _released = true;
                return removed;
            }
            ~Fixture()
            {
                if (!_released)
                {
                    try
                    {
                        Release();
                    }
                    catch (...)
                    {
                    }
                }
            }
        } fixture{scene, manager, manager->GetFocusedElement()};

        fixture._entity = scene->AddObject("VFX component Inspector regression");
        const auto entity = fixture._entity;
        auto &component = scene->GetRegister().AddComponent<ECS::VfxComponent>(entity);
        component._play_on_awake = false;
        component._playback_speed = 1.23456f;
        scene->MarkStructureChanged();
        constexpr f32 kOriginalSpeed = 1.23456f;
        fixture._widget = MakeRef<UI::Widget>();
        fixture._widget->Name("VfxComponentEditorSmoke");
        fixture._widget->SetParent(Application::Get().GetWindowPtr());
        auto content = MakeRef<UI::VerticalBox>();
        fixture._widget->AddToWidget(content);
        manager->RegisterWidget(fixture._widget);
        ComponentEditorContext context;
        context._scene = scene;
        context._entity = entity;
        context._content = content.get();
        context._is_current = [scene, entity]
        {
            return scene == SceneManagement::SceneMgr::Get().ActiveScene() && scene->IsValidEntity(entity);
        };
        fixture._editor = MakeScope<VfxComponentEditor>();
        fixture._editor->Build(context);
        fixture._editor->Refresh(context);
        content->Arrange(0.0f, 0.0f, 900.0f, 1300.0f);
        auto find = [&](auto &&self, UI::UIElement *node, const String &name) -> UI::UIElement *
        {
            if (node->Name() == name)
            {
                return node;
            }
            for (const auto &child: node->GetChildren())
            {
                if (auto *found = self(self, child.get(), name))
                {
                    return found;
                }
            }
            return nullptr;
        };
        auto *speed = dynamic_cast<UI::InputBlock *>(find(find, content.get(), "vfx.component.speed"));
        auto *picker = dynamic_cast<UI::ObjectAssetDropdown *>(find(find, content.get(), "vfx.component.asset"));
        require(speed && picker, "Build must create the real named InputBlock and ObjectAssetDropdown");
        auto dispatch = [](UI::UIElement *target, UI::UIEvent::EType type, u32 key)
        {
            UI::UIEvent event{};
            event._type = type;
            event._key_code = key;
            event._target = target;
            event._current_target = target;
            target->OnEvent(event);
        };
        auto enter = [&]
        {
            speed->RequestFocus();
            require(speed->IsFocused(), "InputBlock public focus path must become active");
            dispatch(speed, UI::UIEvent::EType::kKeyDown, EKey::kRETURN);
        };
        auto current_speed = [&] { return scene->GetRegister().GetComponent<ECS::VfxComponent>(entity)->_playback_speed; };
        Vector<String> checks;
        const auto initial_revision = scene->EditRevision();
        speed->RequestFocus();
        require(speed->IsFocused(), "unchanged InputBlock must receive focus");
        manager->ClearFocus(speed);
        require(current_speed() == kOriginalSpeed && history.UndoCount() == 0u && scene->EditRevision() == initial_revision,
                "unchanged focus loss must preserve exact f32 speed and create no command or scene edit");
        checks.push_back("VFX Inspector unchanged speed focus loss preserves 1.23456f and creates no Undo entry");
        enter();
        require(current_speed() == kOriginalSpeed && history.UndoCount() == 0u && scene->EditRevision() == initial_revision,
                "unchanged Enter must preserve exact f32 speed and create no command or scene edit");
        require(manager->GetFocusedElement() == content.get(), "Enter must retain the VFX content as the shortcut focus owner");
        checks.push_back("VFX Inspector unchanged Enter is a no-op and retains the VFX shortcut owner");
        speed->SetContent("2.75");
        enter();
        require(current_speed() == 2.75f && history.UndoCount() == 1u && history.RedoCount() == 0u,
                "changed Enter and focus-loss callbacks must publish exactly one shared command");
        require(history.Undo()._success && current_speed() == kOriginalSpeed && history.UndoCount() == 0u && history.RedoCount() == 1u,
                "one shared Undo must restore the exact original speed");
        require(history.Redo()._success && current_speed() == 2.75f && history.UndoCount() == 1u && history.RedoCount() == 0u,
                "one shared Redo must restore the edited speed");
        fixture._editor->Refresh(context);
        checks.push_back("VFX Inspector actual speed edit creates one shared Undo/Redo command with exact values");

        scene->GetRegister().RemoveComponent<ECS::VfxComponent>(entity);
        scene->MarkStructureChanged();
        auto rejected_revision = scene->EditRevision();
        speed->SetContent("3.25");
        enter();
        require(!scene->GetRegister().HasComponent<ECS::VfxComponent>(entity) && history.UndoCount() == 1u &&
                        scene->EditRevision() == rejected_revision,
                "old field callbacks must reject a removed component without a command or scene edit");
        checks.push_back("VFX Inspector old controls reject writes after component removal");
        require(scene->DiscardUnpublishedEntity(entity) && !scene->IsValidEntity(entity), "private unpublished leaf must be removed immediately");
        rejected_revision = scene->EditRevision();
        speed->SetContent("4.25");
        enter();
        require(history.UndoCount() == 1u && scene->EditRevision() == rejected_revision,
                "old field callbacks must reject a deleted entity without a command or scene edit");
        checks.push_back("VFX Inspector old controls reject writes after entity deletion");

        dispatch(picker, UI::UIEvent::EType::kMouseClick, EKey::kLBUTTON);
        require(manager->GetPopupWidget() != nullptr, "real ObjectAssetDropdown click must open a popup");
        fixture._editor.reset();
        require(manager->GetPopupWidget() == nullptr && ObjectRegister::Get().Alive(picker) && picker->GetOwningWidget() == fixture._widget.get(),
                "custom editor destruction must close its popup while the widget still owns the live picker");
        speed->SetContent("5.25");
        enter();
        require(history.UndoCount() == 1u && scene->EditRevision() == rejected_revision,
                "retained controls must safely ignore callbacks after their custom editor is destroyed");
        checks.push_back("VFX Inspector popup closes synchronously before live controls are released; expired callbacks do not write");
        require(fixture.Release(), "cleanup must remove only the private entity and release its widget and owned history");
        require(SceneManagement::SceneMgr::Get().ActiveScene() == scene && history.UndoCount() == 0u && history.RedoCount() == 0u,
                "cleanup must preserve the active Scene and leave no fixture commands");
        return checks;
    }
}// namespace Ailu::Tests::VfxComponentEditorSmoke
