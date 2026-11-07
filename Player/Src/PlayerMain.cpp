#include "PlayerApp.h"
#include "../../Test/E2eFrameCapture.h"
#include "../../Test/Physics3DDeliveryRun.h"
#include <shellapi.h>
#include <optional>
#pragma comment(lib, "Shell32.lib")

int WINAPI WinMain(_In_ HINSTANCE hInst, _In_opt_ HINSTANCE hInstPrev, _In_ PSTR cmdline, _In_ int cmdshow)
{
    Ailu::PlayerApp app;
    std::optional<std::filesystem::path> capture_path;
    std::optional<std::filesystem::path> physics_validation;
    Ailu::u32 warmup = 0, samples = 0;
    int argument_count = 0;
    auto *arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
    try
    {
        if (argument_count != 1)
        {
            if (argument_count == 3 && std::wstring(arguments[1]) == L"--physics-validation")
            {
                physics_validation = std::filesystem::absolute(arguments[2]);
                std::filesystem::create_directories(*physics_validation);
                Ailu::Application::SetAppCachePath((*physics_validation / "cache").wstring());
            }
            else
            {
                if (argument_count != 5 || std::wstring(arguments[1]) != L"--e2e-capture")
                    throw std::invalid_argument("Player expects --e2e-capture warmup samples output.csv or --physics-validation output_directory");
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
    if (app.Initialize() != 0)
        return 1;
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
        passed = !capture_path || (capture->Write(*capture_path) &&
            Ailu::Tests::E2eFrameCapture::CaptureScene(capture_path->parent_path() / "golden"));
        if (physics_validation) passed &= physics_run->Passed() && Ailu::Tests::E2eFrameCapture::CaptureScene(*physics_validation / "final-frame");
    }
    catch (const std::exception &error) { std::fprintf(stderr, "%s\n", error.what()); }
    app.Finalize();
    if (physics_validation)
    {
        const auto allocations = Ailu::Physics3DRuntime::GetLiveSdkAllocationCount(), errors = Ailu::Physics3DRuntime::GetSdkErrorCount();
        passed &= allocations == 0 && errors == 0;
        std::ofstream(*physics_validation / "lifecycle.json") << "{\"natural_exit\":true,\"sdk_allocations\":" << allocations
            << ",\"sdk_errors\":" << errors << ",\"passed\":" << (passed ? "true" : "false") << "}\n";
    }
    return passed ? 0 : 1;
}
