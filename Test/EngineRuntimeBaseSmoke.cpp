#include "Framework/Common/Application.h"
#include "Framework/Common/EngineRuntime.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "UI/UIFramework.h"
#include "Render/Shader.h"
#include "Render/RenderDefaults.h"
#include "Render/Font.h"

#include <chrono>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace
{
    bool IsJobSystemUnavailable()
    {
        try
        {
            static_cast<void>(Ailu::JobSystem::Get());
        }
        catch (const std::logic_error &)
        {
            return true;
        }
        catch (...)
        {
        }
        return false;
    }
}

int main(int argc, char **argv)
{
    using namespace Ailu;

    const std::string_view failure_argument = argc > 1 ? std::string_view(argv[1]) : std::string_view{};
    const std::string_view failure_stage = failure_argument == "--fail-after-gpu" ? "after_gpu_runtime" :
                                           failure_argument == "--fail-after-database" ? "after_asset_database" :
                                           failure_argument == "--fail-after-handlers" ? "after_handlers" :
                                           failure_argument == "--fail-after-cpu-metadata" ? "after_cpu_metadata" :
                                                                                           std::string_view{};
    const bool failure_mode = !failure_stage.empty();
    const bool missing_engine_mode = argc > 1 && std::string_view(argv[1]) == "--fail-missing-engine";
    const bool bad_cache_mode = argc > 1 && std::string_view(argv[1]) == "--fail-cache";
    const bool missing_font_mode = argc > 1 && std::string_view(argv[1]) == "--fail-missing-font";
    const bool job_lifecycle_mode = argc > 1 && std::string_view(argv[1]) == "--job-lifecycle";
    namespace fs = std::filesystem;
    const auto run_id = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path run_parent = argc > 2 && (job_lifecycle_mode || failure_argument == "--artifact-root") ? fs::path(argv[2]) :
        fs::path(L"F:/AiluEngine/TestArtifacts/EditorProjectLauncher/EngineRuntimeBaseSmoke");
    const fs::path run_root = run_parent / ("run-" + std::to_string(run_id));
    fs::create_directories(run_root);
    fs::current_path(run_root);
    Application::SetAppCachePath((run_root / L"Cache").wstring());
    LogMgr::Init();
    LogMgr::Get().AddAppender(new FileAppender);

    ApplicationInitContext context;
    context._require_project = false;
    context._graphics_mode = EApplicationGraphicsMode::kOffscreen;
    ApplicationDesc desc;
    desc._window_width = 320u;
    desc._window_height = 200u;
    desc._gameview_width = 320u;
    desc._gameview_height = 200u;
    int failures = 0;

    if (missing_engine_mode)
    {
        context._graphics_mode = EApplicationGraphicsMode::kNone;
        context._runtime_engine_root = (run_root / L"MissingEngine").wstring();
        Application app;
        if (app.Initialize(desc, context) == 0)
        {
            std::cerr << "FAIL missing Engine resource root was accepted\n";
            ++failures;
        }
        app.Finalize();
        if (Application::Instance() != nullptr)
        {
            std::cerr << "FAIL missing-root failure retained an Application singleton\n";
            ++failures;
        }
        LogMgr::Shutdown();
        std::cout << "Application missing Engine root smoke: " << failures << " failures\n";
        return failures == 0 ? 0 : 1;
    }

    if (bad_cache_mode)
    {
        const fs::path cache_blocker = run_root / L"CacheBlocker";
        std::ofstream blocker(cache_blocker, std::ios::binary);
        blocker << "not a directory";
        blocker.close();
        Application::SetAppCachePath(cache_blocker.wstring());
        Application app;
        if (app.Initialize(desc, context) == 0)
        {
            std::cerr << "FAIL unavailable DDC cache root was accepted\n";
            ++failures;
        }
        app.Finalize();
        if (Application::Instance() != nullptr)
        {
            std::cerr << "FAIL cache-root failure retained an Application singleton\n";
            ++failures;
        }

        ApplicationInitContext retry_context = context;
        retry_context._graphics_mode = EApplicationGraphicsMode::kNone;
        Application retry_app;
        if (retry_app.Initialize(desc, retry_context) != 0)
        {
            std::cerr << "FAIL base could not retry after DDC cache-root failure\n";
            ++failures;
        }
        retry_app.Finalize();
        LogMgr::Shutdown();
        std::cout << "Application cache-root failure smoke: " << failures << " failures\n";
        return failures == 0 ? 0 : 1;
    }

    if (missing_font_mode)
    {
        if (argc < 3)
        {
            std::cerr << "FAIL missing Engine root argument for missing-font smoke\n";
            LogMgr::Shutdown();
            return 2;
        }
        context._runtime_engine_root = fs::path(argv[2]).wstring();
        Application app;
        if (app.Initialize(desc, context) == 0)
        {
            std::cerr << "FAIL missing built-in font atlas was accepted\n";
            ++failures;
        }
        app.Finalize();
        if (Application::Instance() != nullptr)
        {
            std::cerr << "FAIL missing-font failure retained an Application singleton\n";
            ++failures;
        }
        LogMgr::Shutdown();
        std::cout << "Application missing built-in font smoke: " << failures << " failures\n";
        return failures == 0 ? 0 : 1;
    }

    if (failure_mode)
    {
        context._graphics_mode = failure_stage == "after_gpu_runtime" ? EApplicationGraphicsMode::kOffscreen
                                                                         : EApplicationGraphicsMode::kNone;
        _putenv_s("AILU_TEST_RESOURCE_INIT_FAILURE_STAGE", failure_stage.data());
        Application failed_app;
        if (failed_app.Initialize(desc, context) == 0)
        {
            std::cerr << "FAIL injected GPU resource initialization error was ignored\n";
            ++failures;
        }
        failed_app.Finalize();
        _putenv_s("AILU_TEST_RESOURCE_INIT_FAILURE_STAGE", "");
        if (Application::Instance() != nullptr)
        {
            std::cerr << "FAIL failed initialization retained an Application singleton\n";
            ++failures;
        }

        ApplicationInitContext retry_context = context;
        retry_context._graphics_mode = EApplicationGraphicsMode::kNone;
        Application retry_app;
        if (retry_app.Initialize(desc, retry_context) != 0 || retry_app.GetPhysics3DRuntime() != nullptr ||
            UI::UIManager::Get() != nullptr)
        {
            std::cerr << "FAIL CPU no-project base could not retry after injected GPU resource failure\n";
            ++failures;
        }
        retry_app.Finalize();
        LogMgr::Shutdown();
        std::cout << "Application injected " << failure_stage << " smoke: " << failures << " failures\n";
        return failures == 0 ? 0 : 1;
    }

    if (job_lifecycle_mode)
    {
        if (!IsJobSystemUnavailable())
        {
            std::cerr << "FAIL JobSystem unexpectedly exists before runtime initialization\n";
            LogMgr::Shutdown();
            return 1;
        }
        JobSystem::Init(2u);
        JobSystem *const initialized_job_system = &JobSystem::Get();
        JobSystem::Init(4u);
        if (initialized_job_system->GetWorkerCount() != 2u || &JobSystem::Get() != initialized_job_system)
            ++failures;
        std::promise<void> resume_job;
        auto handle = initialized_job_system->Dispatch([gate = resume_job.get_future().share(), initialized_job_system]
        {
            if (gate.wait_for(std::chrono::seconds(30)) != std::future_status::ready || &JobSystem::Get() != initialized_job_system)
                throw std::runtime_error("pending job lost its pool during Runtime handoff");
        });

        context._graphics_mode = EApplicationGraphicsMode::kNone;
        Application app;
        const auto result = app.Initialize(desc, context);
        resume_job.set_value();
        if (result != 0)
        {
            std::cerr << "FAIL CPU Application initialization in JobSystem lifecycle smoke\n";
            JobSystem::Shutdown();
            LogMgr::Shutdown();
            return 1;
        }
        if (&JobSystem::Get() != initialized_job_system || JobSystem::Get().GetWorkerCount() != 2u)
        {
            std::cerr << "FAIL EngineRuntime replaced the pre-initialized JobSystem\n";
            ++failures;
        }

        JobSystem::Get().Wait(handle);
        try { handle.Get(); }
        catch (const std::exception &error)
        {
            std::cerr << "FAIL " << error.what() << '\n';
            ++failures;
        }

        EngineRuntime competing_runtime;
        if (competing_runtime.InitializeBase(context, nullptr, desc, {}))
        {
            std::cerr << "FAIL a second runtime acquired the active JobSystem\n";
            ++failures;
        }
        JobSystem::Init(4u);
        JobSystem::Shutdown();
        if (&JobSystem::Get() != initialized_job_system || JobSystem::Get().GetWorkerCount() != 2u)
        {
            std::cerr << "FAIL static Shutdown destroyed an EngineRuntime-owned JobSystem\n";
            ++failures;
        }
        app.Finalize();
        if (!IsJobSystemUnavailable())
        {
            std::cerr << "FAIL EngineRuntime shutdown retained its JobSystem\n";
            ++failures;
        }

        Application restarted_app;
        if (restarted_app.Initialize(desc, context) != 0 || JobSystem::Get().GetWorkerCount() != 6u)
        {
            std::cerr << "FAIL cold Runtime did not start its default pool after handoff shutdown\n";
            ++failures;
        }
        restarted_app.Finalize();
        if (!IsJobSystemUnavailable())
        {
            std::cerr << "FAIL restarted Runtime retained its JobSystem after shutdown\n";
            ++failures;
        }
        LogMgr::Shutdown();
        std::cout << "JobSystem runtime lifecycle smoke: " << failures << " failures\n";
        return failures == 0 ? 0 : 1;
    }

    Application app;
    if (app.Initialize(desc, context) != 0)
    {
        std::cerr << "FAIL no-project Application base initialization\n";
        return 1;
    }

    {
        ResourceMgr &resources = ResourceMgr::Get();
        Path project_path;
        const auto defaults = app.GetRenderDefaults();
        const auto font = defaults ? defaults->DefaultFont() : nullptr;
        const bool font_ready = font && !font->_pages.empty() &&
            std::all_of(font->_pages.begin(), font->_pages.end(), [](const auto &page) { return page._texture != nullptr; });
        if (!resources.HasMountedDomain(EAssetDomain::kEngine) ||
            !resources.HasMountedDomain(EAssetDomain::kEditor) ||
            resources.HasMountedDomain(EAssetDomain::kProject) ||
            ResourceMgr::TryResolveAssetUri("project://Assets/Main.almap", project_path) || !project_path.empty() ||
            app.GetPhysics3DRuntime() != nullptr ||
            resources.Get<Render::Shader>("engine://Shaders/hlsl/default_ui.alasset") == nullptr ||
            !font_ready || resources.Database().Find("engine://Fonts/msdf/Open_Sans/atlas.png").has_value() ||
            Render::Texture::s_p_default_white == nullptr || UI::UIManager::Get() != nullptr)
        {
            std::cerr << "FAIL no-project base missing built-in resources or initialized project services\n";
            ++failures;
        }
    }

    app.Finalize();

    LogMgr::Shutdown();

    std::cout << "Application no-project base smoke: " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
