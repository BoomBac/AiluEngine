#include "Framework/Common/Input.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Render/RenderPipeline.h"
#include "UI/GameUI.h"

namespace Ailu
{
    bool Input::TryGetGameScreenPosition(Vector2f &position)
    {
        position = Vector2f::kZero;
        auto *application = Application::Instance();
        if (application == nullptr || InputRouteState::Get().IsConsumed(InputChannel::kMouse))
            return false;
        auto *pipeline = Render::RenderPipeline::Instance();
        if (pipeline != nullptr && pipeline->IsPresentingToWindow())
        {
            Window *window = application->GetWindowPtr();
            if (window == nullptr || Application::FocusedWindow() != window)
                return false;
            const Vector2f raw_position = GetMousePos(window);
            if (raw_position.x < 0.0f || raw_position.y < 0.0f || raw_position.x >= window->GetWidth() || raw_position.y >= window->GetHeight())
                return false;
            position = raw_position;
            return true;
        }
        auto *game_ui = UI::GameUIService::Get();
        return game_ui != nullptr && game_ui->GameInputWindow() == Application::FocusedWindow() &&
               game_ui->TryMapGameScreenPosition(GetMousePos(game_ui->GameInputWindow()), position);
    }

    InputRouteState &InputRouteState::Get()
    {
        static InputRouteState s_route_state;
        return s_route_state;
    }

    void InputRouteState::BeginFrame()
    {
        _consumed_channels = 0u;
    }

    void InputRouteState::Consume(InputChannel channel)
    {
        _consumed_channels |= static_cast<u8>(channel);
    }

    bool InputRouteState::IsConsumed(InputChannel channel) const
    {
        return (_consumed_channels & static_cast<u8>(channel)) != 0u;
    }

    void InputRouteState::SetOwner(InputChannel channel, EInputOwner owner)
    {
        _GetOwner(channel) = owner;
    }

    void InputRouteState::ClearOwner(InputChannel channel, EInputOwner owner)
    {
        EInputOwner &current_owner = _GetOwner(channel);
        if (owner == EInputOwner::kNone || current_owner == owner)
            current_owner = EInputOwner::kNone;
    }

    EInputOwner InputRouteState::GetOwner(InputChannel channel) const
    {
        return _GetOwner(channel);
    }

    bool InputRouteState::IsOwnedBy(InputChannel channel, EInputOwner owner) const
    {
        return GetOwner(channel) == owner;
    }

    void InputRouteState::CaptureMouse(EInputOwner owner)
    {
        _mouse_capture_owner = owner;
    }

    void InputRouteState::ReleaseMouseCapture(EInputOwner owner)
    {
        if (owner == EInputOwner::kNone || _mouse_capture_owner == owner)
            _mouse_capture_owner = EInputOwner::kNone;
    }

    bool InputRouteState::IsMouseCaptured() const
    {
        return _mouse_capture_owner != EInputOwner::kNone;
    }

    bool InputRouteState::IsMouseCapturedBy(EInputOwner owner) const
    {
        return _mouse_capture_owner == owner;
    }

    EInputOwner &InputRouteState::_GetOwner(InputChannel channel)
    {
        switch (channel)
        {
            case InputChannel::kMouse: return _mouse_owner;
            case InputChannel::kKeyboard: return _keyboard_owner;
            case InputChannel::kText: return _text_owner;
            case InputChannel::kGamepad: return _gamepad_owner;
        }
        return _mouse_owner;
    }

    const EInputOwner &InputRouteState::_GetOwner(InputChannel channel) const
    {
        return const_cast<InputRouteState *>(this)->_GetOwner(channel);
    }

    void Input::NotifyKeyPressed(EKey keycode)
    {
        const auto key_index = static_cast<u32>(keycode);
        if (key_index >= kMaxKeyNum)
            return;

        std::lock_guard lock(s_input_state_mutex);
        if (!s_pending_key_state.test(key_index))
            s_pending_pressed_state.set(key_index);
        s_pending_key_state.set(key_index);
    }

    void Input::NotifyKeyReleased(EKey keycode)
    {
        const auto key_index = static_cast<u32>(keycode);
        if (key_index >= kMaxKeyNum)
            return;

        std::lock_guard lock(s_input_state_mutex);
        if (s_pending_key_state.test(key_index))
            s_pending_released_state.set(key_index);
        s_pending_key_state.reset(key_index);
    }

    void Input::NotifyMouseMove(Window *w, const Vector2f &local_pos)
    {
        std::lock_guard lock(s_mouse_state_mutex);
        s_pending_window_mouse_pos_map[w] = local_pos;
        if (w == &Application::Get().GetWindow())
            s_pending_window_mouse_pos_map[nullptr] = local_pos;
        s_pending_global_mouse_pos = sp_instance != nullptr ? sp_instance->GetGlobalMousePos() : Vector2f::kZero;
        s_has_pending_mouse_state = true;
    }

    void Input::NotifyFocusLost()
    {
        std::lock_guard lock(s_input_state_mutex);
        s_pending_key_state.reset();
        s_pending_pressed_state.reset();
        s_pending_released_state.reset();
    }

    void Input::NotifyWindowClosed(Window *w)
    {
        std::lock_guard lock(s_mouse_state_mutex);
        s_pending_window_mouse_pos_map.erase(w);
        s_window_mouse_pos_map.erase(w);
        if (w == &Application::Get().GetWindow())
        {
            s_pending_window_mouse_pos_map.erase(nullptr);
            s_window_mouse_pos_map.erase(nullptr);
        }
    }

    void Input::BeginFrame()
    {
        {
            std::lock_guard lock(s_input_state_mutex);
            s_pre_key_state = s_cur_key_state;
            s_cur_key_state = s_pending_key_state;
            s_pressed_key_state = s_pending_pressed_state;
            s_released_key_state = s_pending_released_state;
            s_pending_pressed_state.reset();
            s_pending_released_state.reset();
        }

        {
            std::lock_guard lock(s_mouse_state_mutex);
            auto *application = Application::Instance();
            auto *window = application != nullptr ? application->GetWindowPtr() : nullptr;
            if (!s_has_pending_mouse_state && sp_instance != nullptr)
            {
                s_pending_global_mouse_pos = sp_instance->GetGlobalMousePos();
                s_pending_window_mouse_pos_map[nullptr] = sp_instance->GetMousePos(window);
                s_has_pending_mouse_state = true;
            }

            const Vector2f pre_mouse_pos = s_cur_global_mouse_pos;
            s_cur_global_mouse_pos = s_pending_global_mouse_pos;
            s_mouse_pos_delta = s_cur_global_mouse_pos - pre_mouse_pos;
            s_mouse_device_delta = s_mouse_pos_delta;
            if (window != nullptr)
            {
                const u64 mouse_generation = window->GetMouseInputGeneration();
                if (mouse_generation != s_mouse_input_generation)
                    s_mouse_pos_delta = s_mouse_device_delta = Vector2f::kZero;
                s_mouse_input_generation = mouse_generation;
                const Vector2f relative_delta = window->ConsumeRelativeMouseDelta();
                if (window->IsRelativeMouseModeRequested())
                    s_mouse_device_delta = window->IsRelativeMouseMode() ? relative_delta : Vector2f::kZero;
            }
            s_window_mouse_pos_map = s_pending_window_mouse_pos_map;
        }
    }
}
