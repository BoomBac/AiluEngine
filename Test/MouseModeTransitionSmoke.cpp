#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Input.h"
#include "Framework/Common/Log.h"
#include "Input/InputComposite.h"
#include "Input/InputSystem.h"
#include "Platform/WinInputBackend.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    std::ofstream s_report;
    u32 s_checks = 0u;

    void Require(bool condition, const char *message)
    {
        s_report << (condition ? "PASS " : "FAIL ") << message << std::endl;
        if (!condition) throw std::runtime_error(message);
        ++s_checks;
    }

    // Supply a deterministic frame snapshot upstream of the real DLL MouseDevice/KeyboardDevice polling.
    struct FrameSnapshot : Input
    {
        static void Publish(Vector2f delta)
        {
            s_mouse_device_delta = delta;
            s_window_mouse_pos_map[nullptr] = {100.0f, 120.0f};
            s_cur_key_state.reset();
            s_pressed_key_state.reset();
            s_released_key_state.reset();
            for (const auto key : {EKey::kA, EKey::kD, EKey::kSPACE})
            {
                s_cur_key_state.set(key);
                s_pressed_key_state.set(key);
            }
            s_pressed_key_state.set(EKey::kC);
            s_released_key_state.set(EKey::kC);
            InputRouteState::Get().BeginFrame();
        }
    };

    class ControlledGamepad final : public InputDevice
    {
    public:
        ControlledGamepad()
        {
            _device_id = 0xFFE0u;
            _device_name = "ControlledGamepad";
            _control_descs.push_back({"right_trigger", EInputValueType::kAxis1D, 0u});
        }
        void Poll() override {}
        InputValue ReadControl(u16) const override { return InputValue::MakeAxis1D(0.25f); }
        EInputDeviceType GetDeviceType() const override { return EInputDeviceType::kGamepad; }
        bool IsConnected() const override { return true; }
    };

    InputBinding Binding(InputSystem &inputs, const char *path)
    {
        InputBinding binding;
        binding._control_path = path;
        binding._resolved_control = inputs.ResolveControlPath(path);
        Require(binding._resolved_control.IsValid(), "real input control path resolves");
        return binding;
    }

    InputAction ValueAction(InputSystem &inputs, const char *name, const char *path, const char *second_path = nullptr)
    {
        InputAction action(name);
        action.SetActionType(EInputActionType::kValue);
        action.SetValueType(EInputValueType::kAxis1D);
        action.AddBinding(Binding(inputs, path));
        if (second_path != nullptr) action.AddBinding(Binding(inputs, second_path));
        return action;
    }

    void Run()
    {
        InputSystem inputs;
        WinInputBackend backend;
        backend.Initialize(inputs, nullptr);
        const auto gamepad_id = inputs.FindDeviceByType(EInputDeviceType::kGamepad)->GetDeviceId();
        inputs.RemoveDevice(gamepad_id);
        inputs.RegisterDevice(MakeScope<ControlledGamepad>());

        auto map = MakeRef<InputActionMap>("MouseRefresh");
        map->AddAction(ValueAction(inputs, "LookX", "<Mouse>/delta_x"));
        map->AddAction(ValueAction(inputs, "MixedKey", "<Mouse>/delta_x", "<Keyboard>/a"));
        map->AddAction(ValueAction(inputs, "MixedGamepad", "<Mouse>/delta_x", "<Gamepad>/right_trigger"));
        auto override_action = ValueAction(inputs, "Override", "<Mouse>/delta_x");
        override_action.SetValueOverride(InputValue::MakeAxis1D(0.75f));
        map->AddAction(std::move(override_action));
        auto position = ValueAction(inputs, "Position", "<Mouse>/position_x");
        map->AddAction(std::move(position));

        InputAction look2("Look2");
        look2.SetActionType(EInputActionType::kValue);
        look2.SetValueType(EInputValueType::kAxis2D);
        look2.AddBinding(Binding(inputs, "<Mouse>/delta"));
        map->AddAction(std::move(look2));
        InputAction composite("Composite");
        composite.SetActionType(EInputActionType::kValue);
        composite.SetValueType(EInputValueType::kAxis2D);
        auto composite_binding = MakeScope<Axis2DCompositeBinding>();
        composite_binding->_up = Binding(inputs, "<Mouse>/delta_y");
        composite_binding->_right = Binding(inputs, "<Keyboard>/d");
        composite.SetComposite(std::move(composite_binding));
        map->AddAction(std::move(composite));

        InputAction mixed_button("MixedButton");
        mixed_button.AddBinding(Binding(inputs, "<Mouse>/delta_x"));
        mixed_button.AddBinding(Binding(inputs, "<Keyboard>/space"));
        map->AddAction(std::move(mixed_button));
        InputAction tap("Tap");
        tap.AddBinding(Binding(inputs, "<Keyboard>/c"));
        map->AddAction(std::move(tap));

        auto context = MakeRef<InputContext>("Gameplay");
        context->SetConsumeInput(false);
        context->AddActionMap(map);
        inputs.AddRuntimeActionMap(map);
        inputs.PushContext(context);
        u32 dispatched_events = 0u;
        inputs.AddActionEventListener([&](const InputActionEvent &) { ++dispatched_events; });
        u32 button_events = 0u;
        auto *button = inputs.FindAction("MixedButton");
        button->_on_action += [&](const InputActionEvent &) { ++button_events; };

        FrameSnapshot::Publish({40.0f, 20.0f});
        inputs.Update(1.0f / 60.0f);
        Require(inputs.FindAction("LookX")->GetValue().AsAxis1D() == 40.0f, "cached absolute delta exists before mode transition");
        Require(inputs.FindAction("MixedKey")->GetValue().AsAxis1D() == 40.0f, "mouse initially dominates mixed keyboard action");
        Require(button->WasPerformedThisFrame() && button_events == 1u, "mixed button rising edge occurs exactly once");
        Require(inputs.FindAction("Tap")->WasPerformedThisFrame() && !inputs.FindAction("Tap")->GetValue().AsButton(),
                "complete short keyboard tap retains edge with final up value");
        const auto events_before = dispatched_events;
        const auto previous_button_value = button->GetPreviousValue().AsAxis1D();
        inputs.InvalidateMouseDelta();
        Require(inputs.FindAction("LookX")->GetValue().AsAxis1D() == 0.0f, "same-frame stale mouse axis contribution clears");
        Require(inputs.FindAction("Look2")->GetValue().Magnitude() == 0.0f, "same-frame 2D mouse delta contribution clears");
        Require(inputs.FindAction("MixedKey")->GetValue().AsAxis1D() == 1.0f, "mixed action keeps held keyboard contribution");
        Require(inputs.FindAction("MixedGamepad")->GetValue().AsAxis1D() == 0.25f, "mixed action keeps gamepad contribution");
        Require(inputs.FindAction("Override")->HasValueOverride() && inputs.FindAction("Override")->GetValue().AsAxis1D() == 0.75f,
                "explicit action override survives mode transition");
        const auto composite_value = inputs.FindAction("Composite")->GetValue().AsAxis2D();
        Require(composite_value.x == 1.0f && composite_value.y == 0.0f, "composite re-evaluates and keeps non-mouse child contribution");
        Require(inputs.FindAction("Position")->GetValue().AsAxis1D() == 100.0f, "absolute mouse position action stays intact");
        Require(button->GetValue().AsButton() && button->WasPerformedThisFrame() && button_events == 1u &&
                    button->GetPreviousValue().AsAxis1D() == previous_button_value,
                "mixed button value refresh preserves previous state and edge without replaying events");
        Require(inputs.FindAction("Tap")->WasPerformedThisFrame(), "unrelated short tap edge survives mode transition");
        Require(dispatched_events == events_before, "mode invalidation does not dispatch or replay any action event");
        inputs.Update(1.0f / 60.0f);
        Require(inputs.FindAction("LookX")->GetValue().AsAxis1D() == 0.0f, "same-frame repoll cannot resurrect cleared device snapshot");

        auto blocker = MakeRef<InputContext>("Menu");
        blocker->SetPriority(100);
        blocker->SetBlocksLowerContexts(true);
        inputs.PushContext(blocker);
        FrameSnapshot::Publish({80.0f, 20.0f});
        inputs.Update(1.0f / 60.0f);
        Require(inputs.FindAction("MixedKey")->GetValue().AsAxis1D() == 0.0f, "higher context blocks mixed keyboard action");
        inputs.InvalidateMouseDelta();
        Require(inputs.FindAction("MixedKey")->GetValue().AsAxis1D() == 0.0f &&
                    inputs.FindAction("MixedGamepad")->GetValue().AsAxis1D() == 0.0f,
                "mode refresh cannot resurrect mixed actions below a blocking context");
        Require(!button->WasPerformedThisFrame(), "blocked button remains neutral without fabricated edge");
        inputs.RemoveAllContexts();
        backend.Shutdown(inputs);
        FrameSnapshot::Publish(Vector2f::kZero);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    const fs::path output = fs::absolute(argv[1]).lexically_normal();
    if (!output.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || fs::exists(output)) return 2;
    fs::create_directories(output);
    fs::current_path(output);
    s_report.open(output / "report.txt", std::ios::binary);
    LogMgr::Init();
    Allocator::Init();
    int result = 0;
    try
    {
        Run();
        s_report << "PASS checks=" << s_checks << std::endl;
    }
    catch (const std::exception &error)
    {
        s_report << "FAIL " << error.what() << std::endl;
        result = 1;
    }
    std::cout << "MouseModeTransitionSmoke " << (result == 0 ? "PASS" : "FAIL") << " checks=" << s_checks << std::endl;
    return result;
}
