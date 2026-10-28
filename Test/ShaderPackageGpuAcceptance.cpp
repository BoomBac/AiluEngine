#include "PlayerApp.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Log.h"
#include "Platform/WinWindow.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/GraphicsContext.h"
#include "Render/ShaderArtifactCache.h"
#include "Render/ImageCapture/Adapters/RenderGraphImageCaptureBridge.h"
#include <filesystem>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <thread>
#include <Windows.h>
#include <cstdlib>
#include <crtdbg.h>

using namespace Ailu;
using namespace Ailu::Render;

class PackageApplication final : public PlayerApp
{
public:
    void Frame()
    {
        GetWindow().OnUpdate();
        BeginFrame();
        UpdateInputAndEvents(1.0f / 60.0f);
        UpdateResources(1.0f / 60.0f);
        UpdateLayers(1.0f / 60.0f);
        UpdateScenes(1.0f / 60.0f);
        PrepareRender();
        RenderFrame();
        RenderEditor();
        PresentFrame();
        EndFrame();
        GraphicsContext::Get().WaitForGpu();
        ImageCaptureService::Tick();
    }
};

int main()
{
    _set_error_mode(_OUT_TO_STDERR);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    PackageApplication app;
    bool initialized = false;
    try
    {
        Application::SetAppCachePath((std::filesystem::current_path() / "acceptance-cache").wstring());
        if (app.Initialize() != 0) throw std::runtime_error("Player initialization failed");
        initialized = true;
        if (std::getenv("AILU_PSO_ACCEPTANCE_VISIBLE") == nullptr)
            ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
        app.SetMultiThreadRendering(std::getenv("AILU_PSO_ACCEPTANCE_MULTI") != nullptr);
        if (!ShaderArtifactCache::Get().IsPackageStrict()) throw std::runtime_error("strict shader policy was not installed");
        const char *frames_env = std::getenv("AILU_PSO_ACCEPTANCE_FRAMES");
        const u32 warmup_frames = frames_env != nullptr ? static_cast<u32>(std::clamp(std::atoi(frames_env), 4, 600)) : 4u;
        for (u32 frame = 0; frame < warmup_frames; ++frame)
        {
            const auto begin = std::chrono::steady_clock::now();
            app.Frame();
            const auto elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
            if (frame % 30u == 0u || frame + 1u == warmup_frames)
                std::cout << "[PsoAcceptance] frame=" << frame + 1u << " ms=" << elapsed_ms << std::endl;
        }
        ImageCaptureSequenceDesc desc;
        desc._frame_count = 2;
        desc._output_format = EImageCaptureOutputFormat::kPng;
        desc._output_directory = (std::filesystem::path(Application::GetWorkingPath()) / L"M52Capture").wstring();
        const auto session = ImageCaptureService::BeginSequence(desc);
        RenderGraphCaptureSelector selector;
        selector._pass_name = "FinalBlit";
        selector._capture_output = true;
        RenderGraphImageCaptureBridge::SetSelector(session, selector);
        bool completed = false;
        for (u32 frame = 0; frame < 120; ++frame)
        {
            app.Frame();
            const auto status = ImageCaptureService::GetStatus(session);
            if (status._state == EImageCaptureState::kFailed) throw std::runtime_error("RenderGraph capture failed");
            if (status._state == EImageCaptureState::kCompleted) { completed = true; break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        RenderGraphImageCaptureBridge::RemoveSelector(session);
        if (!completed) throw std::runtime_error("RenderGraph FinalBlit capture timed out");
        if (ShaderArtifactCache::Get().Stats()._compiled_variant_count.load() != 0) throw std::runtime_error("runtime shader compilation occurred");
        const auto recipe_stats = GraphicsPipelineStateMgr::Get().GetPrewarmStats();
        const auto runtime_stats = GraphicsPipelineStateMgr::Get().GetRuntimeStats();
        LOG_INFO("[PsoValidation] Acceptance final config debug_layer={} prewarm={} recipe_seen={} recipe_queued={} "
                 "recipe_ready={} recipe_stale={} recipe_failed={} runtime_create_total={} runtime_ready_total={}",
                 g_engine_config._enable_d3d12_debug_layer, g_engine_config.PrewarmRecipe,
                 recipe_stats._seen_count, recipe_stats._queued_count, recipe_stats._ready_count,
                 recipe_stats._stale_count, recipe_stats._failed_count, runtime_stats._native_create_count,
                 runtime_stats._ready_count);
        app.Finalize();
        initialized = false;
        std::cout << "ShaderPackageGpuAcceptance PASS: Player initialization, FinalBlit PNG x2, zero runtime compiles, normal shutdown\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        if (initialized) app.Finalize();
        return 1;
    }
}
