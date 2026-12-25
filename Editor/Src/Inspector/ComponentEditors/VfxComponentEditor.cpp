#include "Inspector/ComponentEditors/VfxComponentEditor.h"
#include "UI/ObjectAssetDropdown.h"
#include "Scene/Components/VfxComponents.h"
#include "Framework/Math/Guid.h"

#include "Automation/AutomationCommand.h"
#include "Framework/Common/Input.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Vfx/VfxAsset.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
#include "Widgets/AssetEditorRegistry.h"

#include <charconv>
#include <cmath>
#include <format>

namespace Ailu::Editor
{
    namespace
    {
        // Retain full Scene/Entity identity around the shared property command, including Undo after PIE or scene replacement.
        class VfxComponentPropertyCommand final : public IEditorCommand
        {
        public:
            VfxComponentPropertyCommand(SceneManagement::Scene &scene, ECS::Entity entity, String path, AutomationValue value)
                : _scene_lifetime(scene.LifetimeReference()), _entity_guid(scene.GetEntityGuid(entity)),
                  _command(MakeTarget(scene, entity), std::move(path), std::move(value))
            {
            }

            EditorCommandResult Validate(EditorCommandContext &context) override
            {
                const auto identity = ValidateIdentity(context);
                return identity._success ? _command.Validate(context) : identity;
            }
            EditorCommandResult Execute(EditorCommandContext &context) override
            {
                const auto identity = ValidateIdentity(context);
                return identity._success ? _command.Execute(context) : identity;
            }
            EditorCommandResult Undo(EditorCommandContext &context) override
            {
                const auto identity = ValidateIdentity(context);
                return identity._success ? _command.Undo(context) : identity;
            }
            StringView Name() const override { return "VFX Component Property"; }
            bool GetPropertyChange(AutomationPropertyChangedEvent &out) const override { return _command.GetPropertyChange(out); }

        private:
            static AutomationTargetRef MakeTarget(SceneManagement::Scene &scene, ECS::Entity entity)
            {
                AutomationTargetRef target;
                target._kind = EAutomationTargetKind::kComponent;
                target._scene_guid = scene.AssetGuid();
                target._entity_guid = scene.GetEntityGuid(entity);
                target._component_type = ECS::VfxComponent::StaticTypeName();
                return target;
            }
            EditorCommandResult ValidateIdentity(const EditorCommandContext &context) const
            {
                const auto lifetime = _scene_lifetime.lock();
                auto *scene = lifetime ? lifetime->_scene : nullptr;
                if (scene == nullptr || scene != context._scene || _entity_guid.IsEmpty())
                {
                    return {false, "scene_revision_conflict", "The original VFX component is no longer available in the active scene"};
                }
                const auto entity = scene->FindEntity(_entity_guid);
                if (!scene->IsValidEntity(entity) || scene->IsEntityPendingDelete(entity) ||
                    !scene->GetRegister().HasComponent<ECS::VfxComponent>(entity))
                {
                    return {false, "scene_revision_conflict", "The original VFX component is no longer available in the active scene"};
                }
                return {true, {}, {}};
            }

            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_lifetime;
            Guid _entity_guid = Guid::EmptyGuid();
            SetPropertyCommand _command;
        };

        const char *PlaybackName(EVfxInstanceState state)
        {
            switch (state)
            {
                case EVfxInstanceState::kPlaying:
                    return "Playing";
                case EVfxInstanceState::kPaused:
                    return "Paused";
                case EVfxInstanceState::kDraining:
                    return "Draining";
                case EVfxInstanceState::kFinished:
                    return "Finished";
                default:
                    return "Stopped";
            }
        }
    }// namespace

    VfxComponentEditor::~VfxComponentEditor()
    {
        _callback_lifetime.reset();
        // ObjectDetail releases custom editors before their controls so popup callbacks still have a live owner.
        auto *widget = _context._content ? _context._content->GetOwningWidget() : nullptr;
        if (auto *manager = UI::UIManager::Get(); manager && widget)
        {
            manager->ClosePopups(const_cast<Window *>(widget->Parent()));
        }
    }

    SceneManagement::Scene *VfxComponentEditor::ResolveScene() const
    {
        const auto lifetime = _scene_lifetime.lock();
        auto *scene = lifetime ? lifetime->_scene : nullptr;
        if (scene == nullptr || scene != SceneManagement::SceneMgr::Get().ActiveScene() || (_context._is_current && !_context._is_current()) ||
            !scene->IsValidEntity(_context._entity) || scene->IsEntityPendingDelete(_context._entity) ||
            !scene->GetRegister().HasComponent<ECS::VfxComponent>(_context._entity))
        {
            return nullptr;
        }
        return scene;
    }

    void VfxComponentEditor::SetError(String message)
    {
        _error = std::move(message);
        if (_error_text != nullptr)
        {
            _error_text->SetText(_error);
            _error_text->SetVisibility(_error.empty() ? UI::EVisibility::kCollapsed : UI::EVisibility::kVisible);
        }
    }

    void VfxComponentEditor::Write(const String &path, AutomationValue value)
    {
        auto *scene = ResolveScene();
        if (scene == nullptr)
        {
            return;
        }
        const auto *component = scene->GetRegister().GetComponent<ECS::VfxComponent>(_context._entity);
        const auto *adapter = AutomationAdapterRegistry::Get().Resolve(ECS::VfxComponent::StaticTypeName());
        if (adapter == nullptr)
        {
            SetError("VFX property adapter is unavailable");
            return;
        }
        const auto before = adapter->ReadProperty(ECS::VfxComponent::StaticTypeName(), component, path);
        if (before._success && before._data == value)
        {
            SetError({});
            return;
        }
        const auto result =
                EditorCommandManager::Get().ExecuteCommand(MakeScope<VfxComponentPropertyCommand>(*scene, _context._entity, path, std::move(value)));
        SetError(result._success ? String{} : result._error_code + ": " + result._message);
        Refresh(_context);
    }

    void VfxComponentEditor::Control(ECS::EVfxPlaybackAction action)
    {
        auto *scene = ResolveScene();
        if (scene == nullptr)
        {
            return;
        }
        auto *system = scene->GetRegister().GetSystem<ECS::VfxSystem>();
        String error;
        if (system == nullptr || !system->Control(scene->GetRegister(), _context._entity, action, error))
        {
            SetError(error.empty() ? "VFX runtime system is unavailable" : error);
            return;
        }
        SetError({});
        Refresh(_context);
    }

    void VfxComponentEditor::CommitNumber(UI::InputBlock *input, const String &path, bool integer)
    {
        const String &text = input->GetContent();
        const char *end = text.data() + text.size();
        if (integer)
        {
            u64 value = 0u;
            const auto parsed = std::from_chars(text.data(), end, value);
            if (parsed.ec != std::errc{} || parsed.ptr != end)
            {
                SetError("Seed must be an unsigned 64-bit integer");
                return;
            }
            Write(path, AutomationValue(value));
        }
        else
        {
            f64 value = 0.0;
            const auto parsed = std::from_chars(text.data(), end, value);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value) || value < 0.0 || value > 64.0)
            {
                SetError("Playback speed must be a finite value in [0, 64]");
                return;
            }
            Write(path, AutomationValue(static_cast<f32>(value)));
        }
    }

    void VfxComponentEditor::Build(ComponentEditorContext &context)
    {
        if (context._scene == nullptr || context._content == nullptr || context.GetComponent<ECS::VfxComponent>() == nullptr)
        {
            return;
        }
        _callback_lifetime = std::make_shared<u8>(0u);
        const std::weak_ptr<u8> callback_lifetime = _callback_lifetime;
        _context = context;
        _scene_lifetime = context._scene->LifetimeReference();
        context._content->OnKeyDown() += [this, callback_lifetime](UI::UIEvent &event)
        {
            if (callback_lifetime.expired() || event._key_code != EKey::kZ || !Input::IsKeyDownAccurate(EKey::kCONTROL))
            {
                return;
            }
            event._is_handled = true;
            // Finish a pending field edit before changing the shared authoring history.
            _context._content->RequestFocus();
            const auto result = Input::IsKeyDownAccurate(EKey::kSHIFT) ? EditorCommandManager::Get().Redo() : EditorCommandManager::Get().Undo();
            SetError(result._success ? String{} : result._error_code + ": " + result._message);
            Refresh(_context);
        };
        const auto *component = context.GetComponent<ECS::VfxComponent>();
        _asset = AddObjectAssetDropdownRow(context._content, "VFX Asset", VfxAsset::StaticType(), component->_asset_guid);
        _asset->Name("vfx.component.asset");
        _asset->_on_object_asset_selected += [this, callback_lifetime](const Guid &guid, const Ref<Object> &)
        {
            if (!callback_lifetime.expired())
            {
                Write("_asset_guid", AutomationValue(guid.ToString()));
            }
        };
        auto *open = AddButtonRow(context._content, "Asset Editor", "Open VFX");
        open->Name("vfx.component.open");
        open->OnMouseClick() += [this, callback_lifetime](UI::UIEvent &event)
        {
            if (callback_lifetime.expired())
            {
                return;
            }
            if (auto *scene = ResolveScene())
            {
                const auto guid = scene->GetRegister().GetComponent<ECS::VfxComponent>(_context._entity)->_asset_guid;
                if (guid.IsEmpty() || !AssetEditorRegistry::Get().Open(guid))
                {
                    SetError("Select a registered VFX asset to open its editor");
                }
            }
            event._is_handled = true;
        };
        _seed_override = AddCheckBoxRow(context._content, "Override Seed", component->_has_seed_override);
        _seed_override->Name("vfx.component.seed_override");
        _seed_override->_on_click += [this, callback_lifetime](bool value)
        {
            if (!callback_lifetime.expired())
            {
                Write("_has_seed_override", AutomationValue(value));
            }
        };
        _seed = AddTextInputRow(context._content, "Seed", std::to_string(component->_seed_override), {});
        _seed->Name("vfx.component.seed");
        _seed->SetTooltip("Unsigned 64-bit seed. Enter or leave the field to commit one undoable edit.");
        _speed = AddTextInputRow(context._content, "Playback Speed", std::format("{}", component->_playback_speed), {});
        _speed->Name("vfx.component.speed");
        _speed->SetTooltip("Configured playback multiplier in [0, 64]. Runtime controls do not edit the asset.");
        const auto bind_number = [this, callback_lifetime](UI::InputBlock *input, String path, bool integer)
        {
            input->_on_submit += [this, callback_lifetime, input, path, integer](String)
            {
                if (!callback_lifetime.expired())
                {
                    CommitNumber(input, path, integer);
                }
            };
            input->_on_focus_lost += [this, callback_lifetime, input, path, integer]()
            {
                if (!callback_lifetime.expired())
                {
                    CommitNumber(input, path, integer);
                }
            };
            input->OnMouseUp() += [this, callback_lifetime, input, path, integer](UI::UIEvent &)
            {
                if (!callback_lifetime.expired() && !input->IsEditing())
                {
                    CommitNumber(input, path, integer);
                }
            };
            input->OnKeyDown() += [this, callback_lifetime, input](UI::UIEvent &event)
            {
                if (callback_lifetime.expired())
                {
                    return;
                }
                if (event._key_code == EKey::kRETURN)
                {
                    // InputBlock clears focus on Enter; retain this Inspector as the shortcut owner.
                    _context._content->RequestFocus();
                }
                else if (event._key_code == EKey::kESCAPE)
                {
                    if (auto *scene = ResolveScene())
                    {
                        const auto *component = scene->GetRegister().GetComponent<ECS::VfxComponent>(_context._entity);
                        const String original = input == _seed ? std::to_string(component->_seed_override) : std::format("{}", component->_playback_speed);
                        input->SetContent(original, false);
                        SetError({});
                    }
                    event._is_handled = true;
                }
            };
        };
        bind_number(_seed, "_seed_override", true);
        bind_number(_speed, "_playback_speed", false);
        _play_on_awake = AddCheckBoxRow(context._content, "Play On Awake", component->_play_on_awake);
        _play_on_awake->Name("vfx.component.play_on_awake");
        _play_on_awake->_on_click += [this, callback_lifetime](bool value)
        {
            if (!callback_lifetime.expired())
            {
                Write("_play_on_awake", AutomationValue(value));
            }
        };
        _auto_destroy = AddCheckBoxRow(context._content, "Auto Destroy", component->_auto_destroy);
        _auto_destroy->Name("vfx.component.auto_destroy");
        _auto_destroy->SetTooltip("Destroys the entire owning entity after drain, only in an allowed runtime clone. Use a dedicated VFX entity.");
        _auto_destroy->_on_click += [this, callback_lifetime](bool value)
        {
            if (!callback_lifetime.expired())
            {
                Write("_auto_destroy", AutomationValue(value));
            }
        };
        _visible = AddCheckBoxRow(context._content, "Visible", component->_visible);
        _visible->Name("vfx.component.visible");
        _visible->_on_click += [this, callback_lifetime](bool value)
        {
            if (!callback_lifetime.expired())
            {
                Write("_visible", AutomationValue(value));
            }
        };
        const auto add_control = [this, callback_lifetime, &context](const String &name, const String &label, ECS::EVfxPlaybackAction action)
        {
            auto *button = AddButtonRow(context._content, "Scene Playback", label);
            button->Name(name);
            button->OnMouseClick() += [this, callback_lifetime, action](UI::UIEvent &event)
            {
                if (callback_lifetime.expired())
                {
                    return;
                }
                Control(action);
                event._is_handled = true;
            };
        };
        add_control("vfx.component.play", "Play", ECS::EVfxPlaybackAction::kPlay);
        add_control("vfx.component.pause", "Pause", ECS::EVfxPlaybackAction::kPause);
        add_control("vfx.component.resume", "Resume", ECS::EVfxPlaybackAction::kResume);
        add_control("vfx.component.restart", "Restart", ECS::EVfxPlaybackAction::kRestart);
        add_control("vfx.component.drain", "Stop Emitting", ECS::EVfxPlaybackAction::kStopEmitting);
        add_control("vfx.component.clear", "Stop and Clear", ECS::EVfxPlaybackAction::kStopAndClear);
        _status = context._content->AddChild<EditorText>("");
        _status->Name("vfx.component.status");
        StyleEditorText(_status, true);
        _status->SetFontRole(UI::EUIFontRole::kMonospace);
        _status->SetAutoWrap(true);
        _status->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        _error_text = context._content->AddChild<EditorText>("");
        _error_text->Name("vfx.component.error");
        _error_text->SetAutoWrap(true);
        StyleEditorText(_error_text);
        _error_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        SetError({});
        Refresh(context);
    }

    void VfxComponentEditor::Refresh(ComponentEditorContext &)
    {
        auto *scene = ResolveScene();
        if (scene == nullptr || _asset == nullptr)
        {
            return;
        }
        const auto *component = scene->GetRegister().GetComponent<ECS::VfxComponent>(_context._entity);
        _asset->SetSelectedGuid(component->_asset_guid);
        _seed_override->SetChecked(component->_has_seed_override, false);
        _play_on_awake->SetChecked(component->_play_on_awake, false);
        _auto_destroy->SetChecked(component->_auto_destroy, false);
        _visible->SetChecked(component->_visible, false);
        if (!_seed->IsEditing() && !_seed->IsDragAdjusting())
        {
            _seed->SetContent(std::to_string(component->_seed_override), false);
        }
        if (!_speed->IsEditing() && !_speed->IsDragAdjusting())
        {
            _speed->SetContent(std::format("{}", component->_playback_speed), false);
        }
        auto *system = scene->GetRegister().GetSystem<ECS::VfxSystem>();
        ECS::VfxRuntimeSnapshot snapshot;
        String error;
        if (system == nullptr || !system->Inspect(scene->GetRegister(), _context._entity, snapshot, error))
        {
            _status->SetText(error.empty() ? "Scene VFX runtime unavailable" : error);
            return;
        }
        u64 capacity = 0u;
        for (const auto &emitter: snapshot._emitters)
        {
            capacity += emitter._capacity;
        }
        _status->SetText(std::format("{} | tick {} | {:.3f}s | Alive {}/{} | dropped {}{}{}", PlaybackName(snapshot._state), snapshot._diagnostics._tick,
                                     snapshot._simulation_time, snapshot._diagnostics._alive, capacity, snapshot._diagnostics._dropped_spawn,
                                     snapshot._error_code.empty() ? "" : " | ", snapshot._error_code));
    }
}// namespace Ailu::Editor
