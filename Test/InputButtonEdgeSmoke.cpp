#include "Framework/Common/Application.h"
#include "Framework/Events/KeyEvent.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Input.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Platform/WinInputBackend.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    std::ofstream s_report;
    u32 s_checks = 0;

    void Require(bool condition, const char *message)
    {
        s_report << (condition ? "PASS " : "FAIL ") << message << std::endl;
        if (!condition) throw std::runtime_error(message);
        ++s_checks;
    }

    // Exercise Application's real platform-event and frame-latch bridge without initializing a window or GPU.
    class CpuInputFrame final : public Application
    {
    public:
        void Latch() { InputRouteState::Get().BeginFrame(); BeginFrame(); }
        void Down(EKey key) { KeyPressedEvent event(static_cast<u8>(key), 1); UpdatePlatformEventState(event); }
        void Up(EKey key) { KeyReleasedEvent event(static_cast<u8>(key)); UpdatePlatformEventState(event); }
        void Tap(EKey key) { Down(key); Up(key); }
    };

    InputBinding Binding(InputSystem &inputs, const char *path)
    {
        InputBinding binding;
        binding._control_path = path;
        binding._resolved_control = inputs.ResolveControlPath(path);
        Require(binding._resolved_control.IsValid(), "real DLL keyboard binding resolves");
        return binding;
    }

    void Run()
    {
        CpuInputFrame app;
        InputSystem inputs;
        WinInputBackend backend;
        backend.Initialize(inputs, nullptr);
        Vector<u32> removed;
        for (const auto &device : inputs.GetDevices())
            if (device->GetDeviceType() != EInputDeviceType::kKeyboard) removed.push_back(device->GetDeviceId());
        for (u32 id : removed) inputs.RemoveDevice(id);
        Require(inputs.GetDevices().size() == 1, "real native keyboard only; no window, mouse, gamepad or SendInput");

        auto map = MakeRef<InputActionMap>("Edges");
        InputAction pause("Pause");
        pause.AddBinding(Binding(inputs, "<Keyboard>/escape"));
        pause.AddBinding(Binding(inputs, "<Keyboard>/space"));
        map->AddAction(std::move(pause));
        InputAction axis("Axis");
        axis.SetActionType(EInputActionType::kValue);
        axis.SetValueType(EInputValueType::kAxis1D);
        auto composite = MakeScope<Axis1DCompositeBinding>();
        composite->_positive = Binding(inputs, "<Keyboard>/escape");
        axis.SetComposite(std::move(composite));
        map->AddAction(std::move(axis));
        auto context = MakeRef<InputContext>("Gameplay");
        context->SetConsumeInput(false);
        context->AddActionMap(map);
        inputs.AddRuntimeActionMap(map);
        inputs.PushContext(context);
        auto *button = inputs.FindAction("Pause");
        auto *movement = inputs.FindAction("Axis");
        Require(button != nullptr && movement != nullptr, "runtime action map activates Button and composite Value actions");
        u32 events = 0, direct_events = 0;
        bool event_pressed = false, direct_pressed = false;
        inputs.AddActionEventListener([&](const InputActionEvent &event)
        {
            if (event._action == button && event._type == EInputActionEventType::kPerformed)
            {
                ++events;
                event_pressed = event._value.AsButton();
            }
        });
        button->_on_action += [&](const InputActionEvent &event)
        {
            if (event._phase == EInputActionPhase::kPerformed)
            {
                ++direct_events;
                direct_pressed = event._value.AsButton();
            }
        };
        const auto tick = [&]() { app.Latch(); inputs.Update(1.0f / 60.0f); };
        tick();
        Require(!button->WasPerformedThisFrame(), "initial neutral frame has no press");

        app.Tap(kESCAPE);
        tick();
        const auto control = button->GetBindings()[0]._resolved_control;
        Require(!Input::IsKeyDown(kESCAPE) && Input::IsKeyJustPressed(kESCAPE) && Input::IsKeyJustReleased(kESCAPE),
                "complete short tap retains physical press and release with final state up");
        Require(!control._device->ReadControl(control._control_index).AsButton() && !button->GetValue().AsButton(),
                "short tap preserves real keyboard and action final up values");
        Require(button->WasPerformedThisFrame() && events == 1 && direct_events == 1 && event_pressed && direct_pressed,
                "short tap performs once with pressed value in action and InputSystem events");
        Require(movement->GetValue().AsAxis1D() == 0.0f && !movement->WasPerformedThisFrame(), "short tap does not fabricate axis motion");
        tick();
        Require(!button->WasPerformedThisFrame() && events == 1 && direct_events == 1, "next frame clears press without duplicate events");

        app.Down(kESCAPE);
        tick();
        Require(button->WasPerformedThisFrame() && button->GetValue().AsButton() && events == 2, "ordinary held press still performs");
        tick();
        Require(!button->WasPerformedThisFrame() && button->GetValue().AsButton() && events == 2, "sustained hold does not repeat");
        app.Up(kESCAPE);
        tick();
        Require(!button->WasPerformedThisFrame() && !button->GetValue().AsButton(), "ordinary release stays neutral without press");

        app.Down(kSPACE);
        tick();
        const u32 held_events = events;
        app.Tap(kESCAPE);
        tick();
        Require(!button->WasPerformedThisFrame() && button->GetValue().AsButton() && events == held_events,
                "short alternate binding does not repeat a Button already held by another binding");
        app.Up(kSPACE);
        tick();

        app.Tap(kESCAPE);
        app.Latch();
        InputRouteState::Get().Consume(InputChannel::kKeyboard);
        inputs.Update(1.0f / 60.0f);
        Require(!button->WasPerformedThisFrame() && events == held_events, "consumed keyboard suppresses latched press");
        tick();
        Require(!button->WasPerformedThisFrame(), "consumed press does not replay after routing unblocks");

        button->SetValueOverride(InputValue::MakeButton(false));
        app.Tap(kESCAPE);
        tick();
        Require(!button->WasPerformedThisFrame() && !button->GetValue().AsButton(), "neutral override cannot be bypassed by physical press");
        button->ClearValueOverride();
        tick();
        button->GetBindings()[0]._processors.push_back(MakeScope<ScaleProcessor>(Vector3f::kZero));
        app.Tap(kESCAPE);
        tick();
        Require(!button->WasPerformedThisFrame(), "processor that removes actuation also suppresses latched press");
        button->GetBindings()[0]._processors.clear();
        button->GetBindings()[0]._processors.push_back(MakeScope<ScaleProcessor>(Vector3f::kOne));
        app.Tap(kESCAPE);
        tick();
        Require(button->WasPerformedThisFrame(), "processor chain preserving actuation allows latched press");
        button->GetBindings()[0]._processors.clear();
        tick();

        button->SetDefaultInteraction(MakeScope<HoldInteraction>(0.5f));
        app.Tap(kESCAPE);
        tick();
        Require(!button->WasPerformedThisFrame(), "short tap cannot bypass an explicit hold duration");
        button->SetDefaultInteraction(nullptr);
        button->GetBindings()[0]._interactions.push_back(MakeScope<HoldInteraction>(0.5f));
        app.Tap(kESCAPE);
        tick();
        Require(!button->WasPerformedThisFrame(), "short tap cannot bypass a binding hold duration");
        button->GetBindings()[0]._interactions.clear();

        auto button_composite = MakeScope<ButtonWithModifierCompositeBinding>();
        button_composite->_modifier = Binding(inputs, "<Keyboard>/left_shift");
        button_composite->_button = Binding(inputs, "<Keyboard>/escape");
        button->SetComposite(std::move(button_composite));
        app.Tap(kESCAPE);
        tick();
        Require(!button->WasPerformedThisFrame(), "latched press cannot bypass an unheld composite modifier");
        inputs.RemoveAllContexts();
        backend.Shutdown(inputs);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
    if (!root.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || fs::exists(root)) return 2;
    fs::create_directories(root);
    fs::current_path(root);
    s_report.open(root / "report.txt", std::ios::binary);
    LogMgr::Init();
    Allocator::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    TimeMgr::Mark();
    Enum::InitTypeInfo();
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
    s_report.close();
    std::cout << "InputButtonEdgeSmoke " << (result == 0 ? "PASS" : "FAIL") << " checks=" << s_checks << std::endl;
    // Process-lifetime reflection and profiling services remain available through DLL static teardown.
    return result;
}
