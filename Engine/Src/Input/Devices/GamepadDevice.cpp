/*
 * @author    : BoomBac
 * @created   : 2026.7
 * @brief     : GamepadDevice – Stub implementation for Phase 2
 *
 * When XInput/GDI are available, PollXInput() will be implemented to read
 * the XInput state. For now this stub returns neutral values.
 */

#include "Input/Devices/GamepadDevice.h"
#include "Framework/Common/Log.h"
#include <algorithm>
#include <cmath>
#ifdef AL_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <Xinput.h>
#endif

namespace Ailu
{
    GamepadDevice::GamepadDevice(u32 player_index)
        : _player_index(player_index)
    {
        _device_name = "Gamepad_" + std::to_string(player_index);
        _device_id = 0x4750 + player_index; // 'GP' prefix + index

        BuildControlDescriptors();
    }

    void GamepadDevice::BuildControlDescriptors()
    {
        _control_descs.clear();
        _control_descs.reserve(static_cast<size_t>(EGamepadControl::kControlCount));

        // --- Buttons ---
        const char *button_names[] = {
            "button_south",   // A
            "button_east",    // B
            "button_west",    // X
            "button_north",   // Y
            "left_shoulder",  // LB
            "right_shoulder", // RB
            "left_thumb",     // LS
            "right_thumb",    // RS
            "start",
            "back",
            "dpad_up",
            "dpad_down",
            "dpad_left",
            "dpad_right",
        };
        for (u16 i = 0; i < 14; ++i)
        {
            InputControlDesc desc;
            desc._name = button_names[i];
            desc._value_type = EInputValueType::kButton;
            desc._index = i;
            _control_descs.push_back(std::move(desc));
        }

        // --- Axes ---
        {
            InputControlDesc desc;
            desc._name = "left_stick_x";
            desc._value_type = EInputValueType::kAxis1D;
            desc._index = static_cast<u16>(EGamepadControl::kLeftStickX);
            _control_descs.push_back(std::move(desc));
        }
        {
            InputControlDesc desc;
            desc._name = "left_stick_y";
            desc._value_type = EInputValueType::kAxis1D;
            desc._index = static_cast<u16>(EGamepadControl::kLeftStickY);
            _control_descs.push_back(std::move(desc));
        }
        {
            InputControlDesc desc;
            desc._name = "left_stick";
            desc._value_type = EInputValueType::kAxis2D;
            desc._index = static_cast<u16>(EGamepadControl::kLeftStick2D);
            _control_descs.push_back(std::move(desc));
        }
        {
            InputControlDesc desc;
            desc._name = "right_stick_x";
            desc._value_type = EInputValueType::kAxis1D;
            desc._index = static_cast<u16>(EGamepadControl::kRightStickX);
            _control_descs.push_back(std::move(desc));
        }
        {
            InputControlDesc desc;
            desc._name = "right_stick_y";
            desc._value_type = EInputValueType::kAxis1D;
            desc._index = static_cast<u16>(EGamepadControl::kRightStickY);
            _control_descs.push_back(std::move(desc));
        }
        {
            InputControlDesc desc;
            desc._name = "right_stick";
            desc._value_type = EInputValueType::kAxis2D;
            desc._index = static_cast<u16>(EGamepadControl::kRightStick2D);
            _control_descs.push_back(std::move(desc));
        }
        {
            InputControlDesc desc;
            desc._name = "left_trigger";
            desc._value_type = EInputValueType::kAxis1D;
            desc._index = static_cast<u16>(EGamepadControl::kLeftTrigger);
            _control_descs.push_back(std::move(desc));
        }
        {
            InputControlDesc desc;
            desc._name = "right_trigger";
            desc._value_type = EInputValueType::kAxis1D;
            desc._index = static_cast<u16>(EGamepadControl::kRightTrigger);
            _control_descs.push_back(std::move(desc));
        }
    }

    void GamepadDevice::SetSimulatedEnabled(bool enabled)
    {
        _use_simulated = enabled;
        if (!enabled)
        {
            _simulated_buttons.fill(false);
            _simulated_axes.fill(0.0f);
        }
        else
        {
            _is_connected = true;
        }
    }

    void GamepadDevice::SetSimulatedButton(EGamepadControl control, bool pressed)
    {
        const u16 index = static_cast<u16>(control);
        if (index >= InputConstants::kMaxGamepadButtons)
            return;
        _use_simulated = true;
        _is_connected = true;
        _simulated_buttons[index] = pressed;
    }

    void GamepadDevice::SetSimulatedAxis(EGamepadControl control, f32 value)
    {
        const u16 raw_index = static_cast<u16>(control);
        if (raw_index < static_cast<u16>(EGamepadControl::kLeftStickX))
            return;
        const u16 axis_index = raw_index - static_cast<u16>(EGamepadControl::kLeftStickX);
        if (axis_index >= InputConstants::kMaxGamepadAxes)
            return;
        _use_simulated = true;
        _is_connected = true;
        _simulated_axes[axis_index] = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
    }

    void GamepadDevice::ClearSimulatedState()
    {
        SetSimulatedEnabled(false);
        _current_buttons.fill(false);
        _previous_buttons.fill(false);
        _current_axes.fill(0.0f);
        _previous_axes.fill(0.0f);
    }

    void GamepadDevice::Poll()
    {
        _previous_buttons = _current_buttons;
        _previous_axes = _current_axes;

        if (_use_simulated)
        {
            _current_buttons = _simulated_buttons;
            _current_axes = _simulated_axes;
            _is_connected = true;
            return;
        }

        _is_connected = PollXInput();
    }

    bool GamepadDevice::PollXInput()
    {
        for (auto &b : _current_buttons) b = false;
        for (auto &a : _current_axes) a = 0.0f;
#ifdef AL_PLATFORM_WINDOWS
        if (!_is_connected && _disconnect_probe_cooldown > 0u)
        {
            --_disconnect_probe_cooldown;
            return false;
        }
        using PFN_XInputGetState = DWORD(WINAPI *)(DWORD, XINPUT_STATE *);
        static PFN_XInputGetState s_xinput_get_state = []() -> PFN_XInputGetState
        {
            const char *dlls[] = {"xinput1_4.dll", "xinput9_1_0.dll", "xinput1_3.dll"};
            for (const char *dll : dlls)
            {
                if (HMODULE module = ::LoadLibraryA(dll))
                {
                    if (auto fn = reinterpret_cast<PFN_XInputGetState>(::GetProcAddress(module, "XInputGetState")))
                        return fn;
                }
            }
            return nullptr;
        }();
        if (s_xinput_get_state == nullptr)
        {
            _disconnect_probe_cooldown = 120u;
            return false;
        }
        XINPUT_STATE state{};
        if (s_xinput_get_state(_player_index, &state) != ERROR_SUCCESS)
        {
            _disconnect_probe_cooldown = 60u;
            return false;
        }
        _disconnect_probe_cooldown = 0u;
        const XINPUT_GAMEPAD &gp = state.Gamepad;
        _current_buttons[static_cast<u16>(EGamepadControl::kButtonSouth)] = (gp.wButtons & XINPUT_GAMEPAD_A) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kButtonEast)] = (gp.wButtons & XINPUT_GAMEPAD_B) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kButtonWest)] = (gp.wButtons & XINPUT_GAMEPAD_X) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kButtonNorth)] = (gp.wButtons & XINPUT_GAMEPAD_Y) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kLeftShoulder)] = (gp.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kRightShoulder)] = (gp.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kLeftThumb)] = (gp.wButtons & XINPUT_GAMEPAD_LEFT_THUMB) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kRightThumb)] = (gp.wButtons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kStart)] = (gp.wButtons & XINPUT_GAMEPAD_START) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kBack)] = (gp.wButtons & XINPUT_GAMEPAD_BACK) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kDpadUp)] = (gp.wButtons & XINPUT_GAMEPAD_DPAD_UP) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kDpadDown)] = (gp.wButtons & XINPUT_GAMEPAD_DPAD_DOWN) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kDpadLeft)] = (gp.wButtons & XINPUT_GAMEPAD_DPAD_LEFT) != 0;
        _current_buttons[static_cast<u16>(EGamepadControl::kDpadRight)] = (gp.wButtons & XINPUT_GAMEPAD_DPAD_RIGHT) != 0;

        auto normalize_thumb = [](SHORT raw, SHORT deadzone) -> f32
        {
            const f32 val = static_cast<f32>(raw);
            if (std::abs(val) <= static_cast<f32>(deadzone))
                return 0.0f;
            const f32 sign = val >= 0.0f ? 1.0f : -1.0f;
            const f32 max_range = val >= 0.0f ? 32767.0f : 32768.0f;
            return sign * std::clamp((std::abs(val) - deadzone) / (max_range - deadzone), 0.0f, 1.0f);
        };
        const u16 axis_base = static_cast<u16>(EGamepadControl::kLeftStickX);
        _current_axes[static_cast<u16>(EGamepadControl::kLeftStickX) - axis_base] = normalize_thumb(gp.sThumbLX, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
        _current_axes[static_cast<u16>(EGamepadControl::kLeftStickY) - axis_base] = normalize_thumb(gp.sThumbLY, XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE);
        _current_axes[static_cast<u16>(EGamepadControl::kRightStickX) - axis_base] = normalize_thumb(gp.sThumbRX, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
        _current_axes[static_cast<u16>(EGamepadControl::kRightStickY) - axis_base] = normalize_thumb(gp.sThumbRY, XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE);
        _current_axes[static_cast<u16>(EGamepadControl::kLeftTrigger) - axis_base] = gp.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD
            ? static_cast<f32>(gp.bLeftTrigger - XINPUT_GAMEPAD_TRIGGER_THRESHOLD) / (255.0f - XINPUT_GAMEPAD_TRIGGER_THRESHOLD) : 0.0f;
        _current_axes[static_cast<u16>(EGamepadControl::kRightTrigger) - axis_base] = gp.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD
            ? static_cast<f32>(gp.bRightTrigger - XINPUT_GAMEPAD_TRIGGER_THRESHOLD) / (255.0f - XINPUT_GAMEPAD_TRIGGER_THRESHOLD) : 0.0f;
        return true;
#else
        return false;
#endif
    }

    InputValue GamepadDevice::ReadControl(u16 control_index) const
    {
        InputValue value;

        switch (static_cast<EGamepadControl>(control_index))
        {
        // --- Buttons ---
        case EGamepadControl::kButtonSouth:
        case EGamepadControl::kButtonEast:
        case EGamepadControl::kButtonWest:
        case EGamepadControl::kButtonNorth:
        case EGamepadControl::kLeftShoulder:
        case EGamepadControl::kRightShoulder:
        case EGamepadControl::kLeftThumb:
        case EGamepadControl::kRightThumb:
        case EGamepadControl::kStart:
        case EGamepadControl::kBack:
        case EGamepadControl::kDpadUp:
        case EGamepadControl::kDpadDown:
        case EGamepadControl::kDpadLeft:
        case EGamepadControl::kDpadRight:
            value._type = EInputValueType::kButton;
            value._value.x = _current_buttons[control_index] ? 1.0f : 0.0f;
            break;

        // --- 1D Axes ---
        case EGamepadControl::kLeftStickX:
            value._type = EInputValueType::kAxis1D;
            value._value.x = _current_axes[static_cast<u16>(EGamepadControl::kLeftStickX) - 14];
            break;
        case EGamepadControl::kLeftStickY:
            value._type = EInputValueType::kAxis1D;
            value._value.x = _current_axes[static_cast<u16>(EGamepadControl::kLeftStickY) - 14];
            break;
        case EGamepadControl::kRightStickX:
            value._type = EInputValueType::kAxis1D;
            value._value.x = _current_axes[static_cast<u16>(EGamepadControl::kRightStickX) - 14];
            break;
        case EGamepadControl::kRightStickY:
            value._type = EInputValueType::kAxis1D;
            value._value.x = _current_axes[static_cast<u16>(EGamepadControl::kRightStickY) - 14];
            break;
        case EGamepadControl::kLeftTrigger:
            value._type = EInputValueType::kAxis1D;
            value._value.x = _current_axes[static_cast<u16>(EGamepadControl::kLeftTrigger) - 14];
            break;
        case EGamepadControl::kRightTrigger:
            value._type = EInputValueType::kAxis1D;
            value._value.x = _current_axes[static_cast<u16>(EGamepadControl::kRightTrigger) - 14];
            break;

        // --- 2D Axes ---
        case EGamepadControl::kLeftStick2D:
            value._type = EInputValueType::kAxis2D;
            value._value = {
                _current_axes[static_cast<u16>(EGamepadControl::kLeftStickX) - 14],
                _current_axes[static_cast<u16>(EGamepadControl::kLeftStickY) - 14],
                0.0f};
            break;
        case EGamepadControl::kRightStick2D:
            value._type = EInputValueType::kAxis2D;
            value._value = {
                _current_axes[static_cast<u16>(EGamepadControl::kRightStickX) - 14],
                _current_axes[static_cast<u16>(EGamepadControl::kRightStickY) - 14],
                0.0f};
            break;

        default:
            break;
        }

        return value;
    }

} // namespace Ailu
