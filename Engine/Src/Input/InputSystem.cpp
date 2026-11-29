/*
 * @author    : BoomBac
 * @created   : 2026.7
 */

#include "Input/InputSystem.h"
#include "Input/Devices/MouseDevice.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Log.h"
#include <algorithm>
#include <sstream>

namespace Ailu
{
    // ========================================================================
    //  Construction
    // ========================================================================
    InputSystem::InputSystem()
    {
        LOG_INFO("InputSystem created");
    }

    InputSystem::~InputSystem()
    {
        RemoveAllContexts();
        _devices.clear();
        LOG_INFO("InputSystem destroyed");
    }

    // ========================================================================
    //  Device management
    // ========================================================================
    void InputSystem::RegisterDevice(Scope<InputDevice> device)
    {
        if (!device)
            return;

        const u32 id = device->GetDeviceId();
        _device_id_to_device[id] = device.get();
        _devices.push_back(std::move(device));

        if (_on_device_connected)
            _on_device_connected(_devices.back().get());

        LOG_INFO("InputSystem: Registered device '{}' (id={})",
                 _devices.back()->GetDeviceName(), id);
    }

    void InputSystem::RemoveDevice(u32 device_id)
    {
        auto it = _device_id_to_device.find(device_id);
        if (it == _device_id_to_device.end())
            return;

        for (auto iter = _devices.begin(); iter != _devices.end(); ++iter)
        {
            if ((*iter)->GetDeviceId() == device_id)
            {
                if (_on_device_disconnected)
                    _on_device_disconnected(device_id);
                _devices.erase(iter);
                break;
            }
        }
        _device_id_to_device.erase(it);
    }

    InputDevice *InputSystem::GetDevice(u32 device_id) const
    {
        auto it = _device_id_to_device.find(device_id);
        return it != _device_id_to_device.end() ? it->second : nullptr;
    }

    InputDevice *InputSystem::FindDeviceByType(EInputDeviceType type) const
    {
        for (const auto &device : _devices)
        {
            if (device->GetDeviceType() == type)
                return device.get();
        }
        return nullptr;
    }

    // ========================================================================
    //  Control path resolution
    // ========================================================================
    ResolvedInputControl InputSystem::ResolveControlPath(StringView path) const
    {
        // Expected format: "<DeviceType>/control_name"
        // e.g. "<Keyboard>/space", "<Mouse>/left_button", "<Gamepad>/left_stick"

        ResolvedInputControl result;

        String path_str(path);

        // Extract device type
        const size_t open_pos = path_str.find('<');
        const size_t close_pos = path_str.find('>');
        if (open_pos == String::npos || close_pos == String::npos || close_pos <= open_pos)
        {
            LOG_WARNING("InputSystem: Invalid control path '{}' – missing <DeviceType>", path_str);
            return result;
        }

        const String device_type_str = path_str.substr(open_pos + 1, close_pos - open_pos - 1);

        // Validate separator: must be "/>" i.e. "/" immediately after ">"
        if (path_str.size() <= close_pos + 1 || path_str[close_pos + 1] != '/')
        {
            LOG_WARNING("InputSystem: Invalid control path '{}' – missing '/' separator after device type", path_str);
            return result;
        }

        const String control_name = path_str.substr(close_pos + 2); // skip ">/"
        if (control_name.empty())
        {
            LOG_WARNING("InputSystem: Invalid control path '{}' – missing control name", path_str);
            return result;
        }

        static const HashMap<String, EInputDeviceType> kDeviceTypeMap = {
            {"Keyboard", EInputDeviceType::kKeyboard},
            {"Mouse", EInputDeviceType::kMouse},
            {"Gamepad", EInputDeviceType::kGamepad},
        };

        auto type_it = kDeviceTypeMap.find(device_type_str);
        if (type_it == kDeviceTypeMap.end())
        {
            LOG_WARNING("InputSystem: Unknown device type '{}' in path '{}'", device_type_str, path_str);
            return result;
        }

        const EInputDeviceType target_type = type_it->second;

        // Prefer connected devices, then fall back to registered descriptors (e.g. an unplugged gamepad).
        for (const bool require_connected : {true, false})
        {
            for (const auto &device : _devices)
            {
                if (device->GetDeviceType() != target_type)
                    continue;
                if (require_connected && !device->IsConnected())
                    continue;
                const u16 control_index = device->FindControlIndex(control_name);
                if (control_index != InputConstants::kInvalidControlIndex)
                {
                    result._device = device.get();
                    result._control_index = control_index;
                    result._value_type = device->GetControlDesc(control_index)._value_type;
                    return result;
                }
            }
        }

        LOG_WARNING("InputSystem: Could not resolve control path '{}' – control '{}' not found",
                    path_str, control_name);
        return result;
    }

    // ========================================================================
    //  Asset loading
    // ========================================================================
    void InputSystem::LoadAsset(const InputActionAsset &asset)
    {
        // --- Store context templates ---
        _context_templates.clear();
        for (const auto &context : asset.GetContexts())
        {
            auto ctx_ref = MakeRef<InputContext>(context);
            // Context activation is runtime state. Templates must remain inactive so PushContext() enables their maps.
            ctx_ref->SetActive(false);
            _context_templates[context.GetName()] = ctx_ref;
        }

        // --- Instantiate action maps ---
        _runtime_action_maps.clear();
        _action_name_to_ptr.clear();
        _action_id_to_ptr.clear();

        for (const auto &action_map : asset.GetActionMaps())
        {
            auto map_ref = MakeRef<InputActionMap>(action_map);
            _runtime_action_maps.push_back(map_ref);

            // Resolve binding paths
            for (auto &action : map_ref->GetActions())
            {
                // Resolve regular bindings
                for (auto &binding : action.GetBindings())
                {
                    if (binding._is_composite || binding._is_part_of_composite)
                        continue;

                    binding._resolved_control = ResolveControlPath(binding._control_path);
                }

                // Resolve composite bindings
                if (auto &composite = action.GetComposite())
                {
                    for (auto *child : composite->GetChildBindings())
                    {
                        child->_resolved_control = ResolveControlPath(child->_control_path);
                    }
                }

                // Build lookup
                _action_name_to_ptr[action.GetName()] = &action;
                _action_id_to_ptr[action.GetId()] = &action;
            }
        }

        // --- Wire up context templates to action maps ---
        for (auto &[name, ctx] : _context_templates)
        {
            Vector<Ref<InputActionMap>> resolved_maps;
            for (const auto &map_name_ref : ctx->GetActionMaps())
            {
                // Find the runtime action map by name
                for (auto &rt_map : _runtime_action_maps)
                {
                    if (rt_map->GetName() == map_name_ref->GetName())
                    {
                        resolved_maps.push_back(rt_map);
                        break;
                    }
                }
            }
            ctx->GetActionMaps() = std::move(resolved_maps);
        }

        LOG_INFO("InputSystem: Loaded asset '{}' with {} action maps, {} contexts",
                 asset.Name(), _runtime_action_maps.size(), _context_templates.size());
    }

    // ========================================================================
    //  Context management
    // ========================================================================
    void InputSystem::PushContext(Ref<InputContext> context)
    {
        if (!context)
            return;

        // Don't push duplicates
        for (const auto &existing : _active_contexts)
        {
            if (existing == context)
                return;
        }

        context->Activate();
        _active_contexts.push_back(std::move(context));
    }

    void InputSystem::PushContext(const String &context_name)
    {
        auto it = _context_templates.find(context_name);
        if (it == _context_templates.end())
        {
            LOG_WARNING("InputSystem: Cannot push unknown context '{}'", context_name);
            return;
        }
        // A context is a logical layer, not a stacked counter. Pushing an already active name must not
        // add a second instance: both instances keep the same action maps enabled, so every action is
        // updated twice per frame and InputAction::ResetFrameState() clears the edge flags set by the
        // first pass, which silently kills WasPerformedThisFrame() (e.g. jump after re-entering Play).
        for (const auto &existing : _active_contexts)
        {
            if (existing != nullptr && existing->GetName() == context_name)
            {
                existing->Activate();
                return;
            }
        }
        // Create a fresh instance from the template
        auto instance = MakeRef<InputContext>(*it->second);
        PushContext(std::move(instance));
    }

    void InputSystem::PopContext(StringView context_name)
    {
        for (auto it = _active_contexts.begin(); it != _active_contexts.end(); ++it)
        {
            if ((*it)->GetName() == context_name)
            {
                (*it)->Deactivate();
                _active_contexts.erase(it);
                return;
            }
        }
        LOG_WARNING("InputSystem: Cannot pop context '{}' – not found in active contexts", context_name);
    }

    void InputSystem::RemoveAllContexts()
    {
        for (auto &ctx : _active_contexts)
            ctx->Deactivate();
        _active_contexts.clear();
    }

    InputContext *InputSystem::FindContext(StringView name)
    {
        for (auto &ctx : _active_contexts)
        {
            if (ctx->GetName() == name)
                return ctx.get();
        }
        auto it = _context_templates.find(String(name));
        return it != _context_templates.end() ? it->second.get() : nullptr;
    }

    const InputContext *InputSystem::FindContext(StringView name) const
    {
        for (const auto &ctx : _active_contexts)
        {
            if (ctx->GetName() == name)
                return ctx.get();
        }
        auto it = _context_templates.find(String(name));
        return it != _context_templates.end() ? it->second.get() : nullptr;
    }

    // ========================================================================
    //  Action queries
    // ========================================================================
    InputAction *InputSystem::FindAction(StringView name)
    {
        auto it = _action_name_to_ptr.find(String(name));
        return it != _action_name_to_ptr.end() ? it->second : nullptr;
    }

    const InputAction *InputSystem::FindAction(StringView name) const
    {
        auto it = _action_name_to_ptr.find(String(name));
        return it != _action_name_to_ptr.end() ? it->second : nullptr;
    }

    InputAction *InputSystem::FindActionById(u32 id)
    {
        auto it = _action_id_to_ptr.find(id);
        return it != _action_id_to_ptr.end() ? it->second : nullptr;
    }

    const InputAction *InputSystem::FindActionById(u32 id) const
    {
        auto it = _action_id_to_ptr.find(id);
        return it != _action_id_to_ptr.end() ? it->second : nullptr;
    }

    InputSystem::ActionEventListenerId InputSystem::AddActionEventListener(ActionEventCallback callback)
    {
        if (!callback)
            return 0u;

        const ActionEventListenerId listener_id = _next_action_event_listener_id++;
        _action_event_listeners.push_back({listener_id, std::move(callback)});
        return listener_id;
    }

    bool InputSystem::RemoveActionEventListener(ActionEventListenerId listener_id)
    {
        const auto iter = std::remove_if(_action_event_listeners.begin(), _action_event_listeners.end(),
                                         [listener_id](const ActionEventListener &listener) { return listener._id == listener_id; });
        if (iter == _action_event_listeners.end())
            return false;
        _action_event_listeners.erase(iter, _action_event_listeners.end());
        return true;
    }

    void InputSystem::AddRuntimeActionMap(Ref<InputActionMap> map)
    {
        if (!map)
            return;
        for (auto &action : map->GetActions())
        {
            _action_name_to_ptr[action.GetName()] = &action;
            _action_id_to_ptr[action.GetId()] = &action;
        }
        _runtime_action_maps.push_back(std::move(map));
    }

    bool InputSystem::RemoveRuntimeActionMap(StringView map_name)
    {
        const auto found = std::find_if(_runtime_action_maps.begin(), _runtime_action_maps.end(),
            [map_name](const Ref<InputActionMap> &map)
            {
                return map && map->GetName() == map_name;
            });
        if (found == _runtime_action_maps.end())
            return false;
        InputActionMap *map = found->get();
        for (auto &action : map->GetActions())
        {
            if (const auto it = _action_name_to_ptr.find(action.GetName());
                it != _action_name_to_ptr.end() && it->second == &action)
                _action_name_to_ptr.erase(it);
            if (const auto it = _action_id_to_ptr.find(action.GetId());
                it != _action_id_to_ptr.end() && it->second == &action)
                _action_id_to_ptr.erase(it);
        }
        _runtime_action_maps.erase(found);
        return true;
    }

    bool InputSystem::SetActionOverride(StringView action_name, const InputValue &value)
    {
        InputAction *action = FindAction(action_name);
        if (action == nullptr)
            return false;
        action->SetValueOverride(value);
        return true;
    }

    void InputSystem::ClearActionOverrides()
    {
        for (const auto &map : _runtime_action_maps)
        {
            if (!map)
                continue;
            for (auto &action : map->GetActions())
                action.ClearValueOverride();
        }
    }

    // ========================================================================
    //  Per-frame update
    // ========================================================================
    void InputSystem::Update(f32 delta_time)
    {
        _current_time += static_cast<f64>(delta_time);
        _last_delta_time = delta_time;
        _consumption_state.Reset();

        PollDevices();
        UpdateContexts(delta_time);
    }

    void InputSystem::PollDevices()
    {
        if (!_device_polling_enabled)
            return;
        for (auto &device : _devices)
        {
            // Poll all devices (even disconnected gamepads so hot-plug / simulated state can activate).
            device->Poll();
            if (device->IsConnected())
            {
                // Track last active device (simple: last polled device that has any actuation)
                // A more sophisticated implementation would check each control.
                _last_active_device = device.get();
            }
        }
    }

    void InputSystem::InvalidateMouseDelta()
    {
        Input::InvalidateMouseDeviceDelta();
        for (auto &device : _devices)
            if (auto *mouse = dynamic_cast<MouseDevice *>(device.get())) mouse->InvalidateDelta();

        const auto uses_mouse_delta = [](const InputBinding &binding)
        {
            const auto &control = binding._resolved_control;
            return control.IsValid() && dynamic_cast<MouseDevice *>(control._device) != nullptr &&
                   control._control_index >= static_cast<u16>(EMouseControl::kDeltaX) &&
                   control._control_index <= static_cast<u16>(EMouseControl::kDelta2D);
        };
        for (auto &context : _active_contexts)
        {
            if (!context->IsActive()) continue;
            for (auto &map : context->GetActionMaps())
            {
                if (!map || !map->IsEnabled()) continue;
                for (auto &action : map->GetActions())
                {
                    bool affected = std::any_of(action.GetBindings().begin(), action.GetBindings().end(), uses_mouse_delta);
                    if (const auto &composite = action.GetComposite())
                        for (const auto *child : composite->GetChildBindings())
                            if (child != nullptr && uses_mouse_delta(*child)) affected = true;
                    if (affected) action.RefreshCurrentValue();
                }
            }
            if (context->BlocksLowerContexts()) break;
        }
    }

    void InputSystem::UpdateContexts(f32 delta_time)
    {
        SortContexts();

        InputActionUpdateContext action_ctx;
        action_ctx._time = _current_time;
        action_ctx._delta_time = delta_time;

        const InputRouteState &route_state = InputRouteState::Get();
        const auto is_binding_consumed = [&](const InputBinding &binding, bool check_route_state) -> bool
        {
            if (!binding._resolved_control.IsValid())
                return false;
            if (_consumption_state.IsConsumed(binding._resolved_control.Hash()))
                return true;
            if (!check_route_state || binding._resolved_control._device == nullptr)
                return false;
            switch (binding._resolved_control._device->GetDeviceType())
            {
            case EInputDeviceType::kMouse:
                return route_state.IsConsumed(InputChannel::kMouse);
            case EInputDeviceType::kKeyboard:
                return route_state.IsConsumed(InputChannel::kKeyboard);
            case EInputDeviceType::kGamepad:
                return route_state.IsConsumed(InputChannel::kGamepad);
            default:
                return false;
            }
        };

        for (size_t ctx_index = 0u; ctx_index < _active_contexts.size(); ++ctx_index)
        {
            auto &context = _active_contexts[ctx_index];
            if (!context->IsActive())
                continue;

            const bool check_route_state = !context->IsUIContext();

            // Update all action maps in this context
            for (auto &action_map : context->GetActionMaps())
            {
                if (!action_map || !action_map->IsEnabled())
                    continue;

                for (auto &action : action_map->GetActions())
                {
                    for (auto &binding : action.GetBindings())
                        binding.SetConsumed(is_binding_consumed(binding, check_route_state));
                    if (auto &composite = action.GetComposite())
                    {
                        for (auto *child : composite->GetChildBindings())
                            if (child != nullptr)
                                child->SetConsumed(is_binding_consumed(*child, check_route_state));
                    }
                }

                action_map->Update(action_ctx);

                // Mark consumed controls
                if (context->ConsumeInput())
                {
                    for (auto &action : action_map->GetActions())
                    {
                        if (!action.IsEnabled())
                            continue;

                        if (action.WasPerformedThisFrame() ||
                            action.WasStartedThisFrame())
                        {
                            ConsumeActionControls(action);
                        }
                    }
                }

                // Dispatch action events
                for (auto &action : action_map->GetActions())
                {
                    if (!action.IsEnabled())
                        continue;

                    auto dispatch_event = [this, &action](EInputActionEventType type)
                    {
                        InputActionEvent event;
                        event._action = &action;
                        event._value = type == EInputActionEventType::kPerformed ? action.GetPerformedValue() : action.GetValue();
                        event._phase = action.GetPhase();
                        event._type = type;
                        event._time = _current_time;
                        DispatchActionEvent(event);
                    };
                    if (action.WasStartedThisFrame()) dispatch_event(EInputActionEventType::kStarted);
                    if (action.WasPerformedThisFrame()) dispatch_event(EInputActionEventType::kPerformed);
                    if (action.WasCanceledThisFrame()) dispatch_event(EInputActionEventType::kCanceled);
                    if (action.ValueChangedThisFrame()) dispatch_event(EInputActionEventType::kValueChanged);
                }
            }

            // Check if this context blocks lower contexts
            if (context->BlocksLowerContexts())
            {
                for (size_t lower_index = ctx_index + 1u; lower_index < _active_contexts.size(); ++lower_index)
                {
                    auto &lower_ctx = _active_contexts[lower_index];
                    if (!lower_ctx || !lower_ctx->IsActive())
                        continue;
                    for (auto &action_map : lower_ctx->GetActionMaps())
                    {
                        if (!action_map || !action_map->IsEnabled())
                            continue;
                        for (auto &action : action_map->GetActions())
                            action.ResetToNeutral();
                    }
                }
                break;
            }
        }
    }

    void InputSystem::ResetFrameState()
    {
        _consumption_state.Reset();
    }

    void InputSystem::SortContexts()
    {
        std::sort(_active_contexts.begin(), _active_contexts.end(),
                  [](const Ref<InputContext> &lhs, const Ref<InputContext> &rhs) {
                      return lhs->GetPriority() > rhs->GetPriority();
                  });
    }

    void InputSystem::ConsumeActionControls(const InputAction &action)
    {
        for (const auto &binding : action.GetBindings())
        {
            if (binding._resolved_control.IsValid())
            {
                _consumption_state.Consume(binding._resolved_control.Hash());
            }
        }

        // Check composite children
        if (const auto &composite = action.GetComposite())
        {
            for (const auto *child : composite->GetChildBindings())
            {
                if (child->_resolved_control.IsValid())
                {
                    _consumption_state.Consume(child->_resolved_control.Hash());
                }
            }
        }
    }

    bool InputSystem::AreActionControlsConsumed(const InputAction &action) const
    {
        for (const auto &binding : action.GetBindings())
        {
            if (binding._resolved_control.IsValid() &&
                _consumption_state.IsConsumed(binding._resolved_control.Hash()))
                return true;
        }
        return false;
    }

    void InputSystem::DispatchActionEvent(const InputActionEvent &event)
    {
        for (auto &listener : _action_event_listeners)
        {
            if (listener._callback)
                listener._callback(event);
        }
    }

    // ========================================================================
    //  Debug
    // ========================================================================
    void InputSystem::DebugPrint() const
    {
        LOG_DEBUG("=== InputSystem Debug ===");
        LOG_DEBUG("  Devices ({}) :", _devices.size());
        for (const auto &device : _devices)
        {
                LOG_DEBUG("    [{}] {} ({}) connected={}",
                     device->GetDeviceId(), device->GetDeviceName(),
                     static_cast<int>(device->GetDeviceType()),
                     device->IsConnected());
        }

        LOG_DEBUG("  Active Contexts ({}) :", _active_contexts.size());
        for (const auto &ctx : _active_contexts)
        {
            LOG_INFO("    {} (priority={}, blocking={}, consuming={}, active={})",
                     ctx->GetName(), ctx->GetPriority(),
                     ctx->BlocksLowerContexts(), ctx->ConsumeInput(),
                     ctx->IsActive());
            for (const auto &map : ctx->GetActionMaps())
            {
                if (map)
                    LOG_DEBUG("      ActionMap: {} (enabled={}, actions={})",
                             map->GetName(), map->IsEnabled(), map->ActionCount());
            }
        }

        LOG_DEBUG("  Consumed controls: {}", _consumption_state._consumed_control_ids.size());
    }

} // namespace Ailu
