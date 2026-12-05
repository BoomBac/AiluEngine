#include "PlayerApp.h"
#include "PlayerRunProbe.h"
#include "Framework/Common/BuildIdentity.h"
#include "../../Test/E2eFrameCapture.h"
#include "../../Test/Physics3DDeliveryRun.h"
#include <shellapi.h>
#include <optional>
#pragma comment(lib, "Shell32.lib")

namespace
{
    class PlayerFinalizer
    {
    public:
        PlayerFinalizer(Ailu::PlayerApp &app, Ailu::PlayerRunProbe *probe) : _app(app), _probe(probe) {}
        ~PlayerFinalizer()
        {
            if (!_active) return;
            try { Finalize(false); }
            catch (const std::exception &error)
            {
                std::fprintf(stderr, "Player finalization failed: %s\n", error.what());
                if (_probe != nullptr) _probe->Failed("finalization", error.what());
            }
        }
        void Finalize(bool succeeded)
        {
            if (!_active) return;
            _active = false;
            if (_probe != nullptr) _probe->Detach();
            _app.Finalize();
            if (_probe != nullptr) _probe->Finalized(succeeded);
        }
    private:
        Ailu::PlayerApp &_app;
        Ailu::PlayerRunProbe *_probe = nullptr;
        bool _active = true;
    };
}

int WINAPI WinMain(_In_ HINSTANCE hInst, _In_opt_ HINSTANCE hInstPrev, _In_ PSTR cmdline, _In_ int cmdshow)
{
    std::optional<std::filesystem::path> capture_path;
    std::optional<std::filesystem::path> physics_validation;
    Ailu::u32 warmup = 0, samples = 0;
    int argument_count = 0;
    auto *arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
    if (arguments == nullptr)
        return 1;
    if (argument_count == 2 && (std::wstring(arguments[1]) == L"--version" || std::wstring(arguments[1]) == L"--version-json"))
    {
        const bool json = std::wstring(arguments[1]) == L"--version-json";
        LocalFree(arguments);
        const auto &component = Ailu::GetPlayerBuildIdentity();
        const auto &engine = Ailu::GetEngineBuildIdentity();
        const std::string text = json
            ? std::string("{\"componentIdentity\":") + component._identity_json + ",\"engineIdentity\":" + engine._identity_json + "}\n"
            : Ailu::DescribeBuildIdentity(component, false) + "\nLoaded " + Ailu::DescribeBuildIdentity(engine, false) + "\n";
        HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
        if ((output == nullptr || output == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS))
            output = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD written = 0u;
        return WriteFile(output, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size() ? 0 : 1;
    }
    Ailu::PlayerApp app;
    std::unique_ptr<Ailu::PlayerRunProbe> run_probe;
    try
    {
        if (argument_count != 1)
        {
            const bool hidden_probe = argument_count == 6 && std::wstring(arguments[4]) == L"--graphics" &&
                                      std::wstring(arguments[5]) == L"hidden-compat";
            if ((argument_count == 4 || hidden_probe) && std::wstring(arguments[1]) == L"--run-probe")
            {
                if (hidden_probe)
                {
                    app.SetLaunchGraphicsMode(Ailu::EApplicationGraphicsMode::kHiddenCompat);
                }
                run_probe = std::make_unique<Ailu::PlayerRunProbe>(app, Ailu::PathUtils::ToUtf8(Ailu::Path(arguments[2])), Ailu::Path(arguments[3]));
            }
            else if (argument_count == 3 && std::wstring(arguments[1]) == L"--physics-validation")
            {
                physics_validation = std::filesystem::absolute(arguments[2]);
                std::filesystem::create_directories(*physics_validation);
                Ailu::Application::SetAppCachePath((*physics_validation / "cache").wstring());
            }
            else
            {
                if (argument_count != 5 || std::wstring(arguments[1]) != L"--e2e-capture")
                    throw std::invalid_argument("Player expects --run-probe run_id fresh_output_directory [--graphics hidden-compat], "
                                                "--e2e-capture warmup samples output.csv, "
                                                "or --physics-validation output_directory");
                auto parse_count = [](const wchar_t *text)
                {
                    size_t consumed = 0;
                    const auto value = std::stoul(text, &consumed);
                    if (consumed != std::wcslen(text) || value < 1 || value > 10000) throw std::invalid_argument("Invalid frame count");
                    return static_cast<Ailu::u32>(value);
                };
                warmup = parse_count(arguments[2]);
                samples = parse_count(arguments[3]);
                capture_path = std::filesystem::absolute(arguments[4]);
            }
        }
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        LocalFree(arguments);
        return 1;
    }
    LocalFree(arguments);
    PlayerFinalizer finalizer(app, run_probe.get());
    try
    {
        const int result = app.Initialize();
        if (result != 0)
        {
            if (run_probe != nullptr) run_probe->InitializationFailed(result, "Player initialization did not complete");
            return 1;
        }
        if (run_probe != nullptr) run_probe->Initialized();
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        if (run_probe != nullptr) run_probe->Failed("initialization", error.what());
        return 1;
    }
    bool passed = false;
    try
    {
        std::unique_ptr<Ailu::Tests::E2eFrameCapture> capture;
        std::unique_ptr<Ailu::Tests::Physics3DDelivery::ApplicationRun> physics_run;
        if (physics_validation)
        {
            Ailu::Tests::Physics3DDelivery::Check(Ailu::SceneManagement::SceneMgr::Get().IsPlaying() && app._is_playing_mode,
                "Normal Player initialization must enter gameplay before the validation runner is installed");
            physics_run = std::make_unique<Ailu::Tests::Physics3DDelivery::ApplicationRun>(app, *physics_validation);
        }
        if (capture_path)
        {
            Ailu::Tests::E2eFrameCapture::AwaitForeground(app, capture_path->parent_path() / "ready.json");
            capture = std::make_unique<Ailu::Tests::E2eFrameCapture>(app, warmup, samples);
        }
        app.Tick(16.6f);
        if (run_probe != nullptr) run_probe->LoopExited();
        passed = !capture_path || (capture->Write(*capture_path) &&
            Ailu::Tests::E2eFrameCapture::CaptureScene(capture_path->parent_path() / "golden"));
        if (physics_validation) passed &= physics_run->Passed() && Ailu::Tests::E2eFrameCapture::CaptureScene(*physics_validation / "final-frame");
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        if (run_probe != nullptr) run_probe->Failed("running", error.what());
    }
    try { finalizer.Finalize(passed); }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        if (run_probe != nullptr) run_probe->Failed("finalization", error.what());
        return 1;
    }
    if (run_probe != nullptr) passed &= run_probe->Passed();
    if (physics_validation)
    {
        const auto allocations = Ailu::Physics3DRuntime::GetLiveSdkAllocationCount(), errors = Ailu::Physics3DRuntime::GetSdkErrorCount();
        passed &= allocations == 0 && errors == 0;
        std::ofstream(*physics_validation / "lifecycle.json") << "{\"natural_exit\":true,\"sdk_allocations\":" << allocations
            << ",\"sdk_errors\":" << errors << ",\"passed\":" << (passed ? "true" : "false") << "}\n";
    }
    return passed ? 0 : 1;
}
