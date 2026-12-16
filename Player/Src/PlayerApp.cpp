#include "Framework/Common/Log.h"
#include <algorithm>
#include "Framework/Common/StringConversion.h"
#include "PlayerApp.h"
#include "Scene/Components/CameraComponents.h"
#include "Framework/Events/WindowEvent.h"
#include "PlayerRunProbe.h"

#include "BuildPipeline/PackageManifest.h"

#include "Framework/Common/FileManager.h"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Objects/JsonArchive.h"
#include "Render/Camera.h"
#include "Render/GraphicsContext.h"
#include "Render/RenderPipeline.h"
#include "Scene/Scene.h"
#include "Scene/SceneStreamingSystem.h"

#include <document.h>
#include <system_error>
#include <cstdio>
#include <chrono>

namespace Ailu
{
    namespace
    {
        bool HasParentPath(const fs::path &path)
        {
            for (const auto &part: path)
            {
                if (part == L"..")
                    return true;
            }
            return false;
        }

        bool IsWithinDirectory(const fs::path &root, const fs::path &path)
        {
            const fs::path relative_path = path.lexically_relative(root);
            if (relative_path.empty() || relative_path.is_absolute())
                return relative_path.empty();

            return !HasParentPath(relative_path);
        }

        bool ResolvePackageDirectory(const fs::path &package_root, const char *field_name, const char *value, WString &resolved_path)
        {
            const WString value_w = ToWChar(value);
            const fs::path relative_path(value_w);
            if (value_w.empty() || PathUtils::IsSystemPath(value_w) || relative_path.has_root_path() || HasParentPath(relative_path))
            {
                LOG_ERROR("player.json field '{}' must be a package-relative directory without '..'", field_name);
                return false;
            }

            std::error_code error;
            const fs::path canonical_root = fs::weakly_canonical(package_root, error);
            const fs::path canonical_path = fs::weakly_canonical(canonical_root / relative_path, error);
            if (error || !fs::is_directory(canonical_path, error) || error || !IsWithinDirectory(canonical_root, canonical_path))
            {
                LOG_ERROR("player.json field '{}' resolves outside the package or is not an existing directory", field_name);
                return false;
            }

            resolved_path = PathUtils::FormatFilePath(canonical_path.wstring());
            return true;
        }

        bool ValidateStartupScene(const char *value, String &scene_path)
        {
            const String uri = String(value);
            String scheme;
            if (uri.starts_with("engine://"))
                scheme = "engine://";
            else if (uri.starts_with("project://"))
                scheme = "project://";
            else
            {
                LOG_ERROR("player.json field 'startupScene' must use engine:// or project://");
                return false;
            }

            String relative_path = uri.substr(scheme.size());
            const fs::path relative_fs_path(relative_path);
            if (relative_path.empty() || relative_fs_path.has_root_path() || HasParentPath(relative_fs_path))
            {
                LOG_ERROR("player.json field 'startupScene' must not contain an absolute path or '..'");
                return false;
            }

            scene_path = scheme + PathUtils::FormatFilePath(relative_path);
            return true;
        }
    }

    int PlayerApp::Initialize()
    {
        LogMgr::Init();
        _log_initialized = true;
        LOG_INFO("[BuildIdentity] {}", DescribeBuildIdentity(GetPlayerBuildIdentity(), true));
        LOG_INFO("[LoadedEngine] {}", DescribeBuildIdentity(GetEngineBuildIdentity(), true));
        const auto startup_begin = std::chrono::steady_clock::now();
        auto stage_begin = startup_begin;
        auto log_stage = [&](const char *stage)
        {
            const auto now = std::chrono::steady_clock::now();
            LOG_INFO("[StartupTiming] Player stage={} ms={} total_ms={}", stage,
                     std::chrono::duration<double, std::milli>(now - stage_begin).count(),
                     std::chrono::duration<double, std::milli>(now - startup_begin).count());
            stage_begin = now;
        };
        _launch_config_path = GetWorkingPath() + L"player.json";
        ApplicationInitContext init_ctx;
        init_ctx._graphics_mode = _launch_graphics_mode;
        init_ctx._runtime_mode = EApplicationRuntimeMode::kPackagedPlayer;
        Build::PackageManifest runtime_manifest;
        if (!LoadLaunchConfig(init_ctx, runtime_manifest))
        {
            LogMgr::Shutdown();
            _log_initialized = false;
            return 1;
        }
        if (!_probe_user_data_root.empty()) _user_data_root = PathUtils::NormalizeDirectoryPath(_probe_user_data_root.wstring());

        log_stage("LaunchConfigAndManifest");
        ApplicationDesc desc{};
        desc._window_width = _window_width;
        desc._window_height = _window_height;
        desc._gameview_width = _window_width;
        desc._gameview_height = _window_height;

        init_ctx._runtime_project_root = PathUtils::NormalizeDirectoryPath(fs::path(_launch_config_path).parent_path().wstring());
        init_ctx._runtime_engine_root = _engine_root_path;
        init_ctx._runtime_asset_root = _project_root_path;
        init_ctx._runtime_user_data_root = _user_data_root;
        const auto default_cache_path = PathUtils::NormalizeDirectoryPath(Application::GetWorkingPath() + L"cache/");
        if (PathUtils::NormalizeDirectoryPath(Application::GetAppCachePath()) == default_cache_path)
            Application::SetAppCachePath(init_ctx._runtime_user_data_root + L"cache/");
        init_ctx._runtime_startup_scene = ToWChar(_startup_scene_path);

        _application_initialize_started = true;
        auto ret = Application::Initialize(desc, init_ctx);
        if (ret != 0)
        {
            Finalize();
            return ret;
        }

        log_stage("ApplicationInitialize");
        if (_run_probe != nullptr) _run_probe->BindScriptEvents();
        const Path scene_system_path = AssetSystem::GetResSysPath(_startup_scene_path);
        if (!FileManager::Exist(scene_system_path))
        {
            LOG_ERROR("Player startup scene does not exist: {}", PathUtils::ToUtf8(scene_system_path));
            Finalize();
            return 1;
        }

        _pipeline = AL_NEW_TAG(EMemoryTag::kRenderer, Render::RenderPipeline);
        log_stage("RenderPipelineConstruct");
        _pipeline->SetWindowPresentation(true);
        Render::RenderPipeline::Register(_pipeline);
        auto &scenes = SceneManagement::SceneMgr::Get();
        String scene_error;
        if (!scenes.OpenPlayerScene(_startup_scene_path, &scene_error))
        {
            LOG_ERROR("Player failed to load startup scene: {}: {}", _startup_scene_path, scene_error);
            Finalize();
            return 1;
        }
        log_stage("OpenScene");
        scenes.Tick(0.0f);
        UpdateStreamingSource();
        if (!scenes.WaitForStreamingReady(30.0f, &scene_error))
        {
            LOG_ERROR("Player initial streaming region failed: {}", scene_error);
            Finalize();
            return 1;
        }
        scenes.Tick(0.0f);
        BindActiveSceneCamera();
        _streaming_source_subscription = _before_update.Subscribe([this] { UpdateStreamingSource(); });
        LOG_INFO("Player startup scene loaded: {}", _startup_scene_path);
        log_stage("SceneTickAndCamera");
        return 0;
    }

    void PlayerApp::Finalize()
    {
        if (_run_probe != nullptr) _run_probe->Detach();
        if (_finalization_started) return;
        _finalization_started = true;
        _before_update.Unsubscribe(_streaming_source_subscription);
        _streaming_source_subscription = 0u;
        if (_pipeline != nullptr)
        {
            SetMultiThreadRendering(false);
            if (Render::g_pGfxContext != nullptr) Render::g_pGfxContext->WaitForGpu();
        }
        Render::RenderPipeline::Register(nullptr);
        AL_DELETE(_pipeline);
        _pipeline = nullptr;
        if (_application_initialize_started) Application::Finalize();
        if (_log_initialized) LogMgr::Shutdown();
        _log_initialized = false;
    }

    void PlayerApp::SetRunProbe(PlayerRunProbe *probe, const Path &user_data_root)
    {
        _run_probe = probe;
        _probe_user_data_root = user_data_root;
    }

    bool PlayerApp::OnWindowResize(WindowResizeEvent &e)
    {
        Application::OnWindowResize(e);
        if (Render::Camera::sCurrent)
        {
            Render::Camera::sCurrent->OutputSize(static_cast<u16>(e.GetWidth()), static_cast<u16>(e.GetHeight()));
            Render::Camera::sCurrent->RecalculateMatrix(true);
        }
        return false;
    }

    bool PlayerApp::LoadLaunchConfig(ApplicationInitContext &init_context, Build::PackageManifest &manifest)
    {
        String config_text;
        if (!FileManager::ReadFile(_launch_config_path, config_text))
        {
            LOG_ERROR(L"Player launch config not found: {}", _launch_config_path);
            return false;
        }

        rapidjson::Document doc;
        doc.Parse(config_text.c_str());
        if (doc.HasParseError() || !doc.IsObject())
        {
            LOG_ERROR(L"Failed to parse player config: {}", _launch_config_path);
            return false;
        }

        if (!doc.HasMember("version") || !doc["version"].IsUint() || doc["version"].GetUint() != 1u)
        {
            LOG_ERROR("player.json requires integer version 1");
            return false;
        }

        _user_data_root = Application::GetUserHomePath() + L"AiluEngine/Player/";
        if (doc.HasMember("userDataRoot"))
        {
            if (!doc["userDataRoot"].IsString() || doc["userDataRoot"].GetStringLength() == 0u)
            {
                LOG_ERROR("player.json field 'userDataRoot' must be a nonempty absolute directory");
                std::fprintf(stderr, "player.json field 'userDataRoot' must be a nonempty absolute directory\n");
                return false;
            }
            const fs::path user_data_root(ToWChar(String(doc["userDataRoot"].GetString(), doc["userDataRoot"].GetStringLength())));
            if (!user_data_root.is_absolute() || HasParentPath(user_data_root))
            {
                LOG_ERROR("player.json field 'userDataRoot' must be absolute without '..'");
                std::fprintf(stderr, "player.json field 'userDataRoot' must be absolute without '..'\n");
                return false;
            }
            _user_data_root = PathUtils::NormalizeDirectoryPath(user_data_root.lexically_normal().wstring());
        }

        const fs::path config_dir = fs::path(_launch_config_path).parent_path();
        if (!doc.HasMember("engineRoot") || !doc["engineRoot"].IsString() ||
            !ResolvePackageDirectory(config_dir, "engineRoot", doc["engineRoot"].GetString(), _engine_root_path))
            return false;
        if (!doc.HasMember("projectRoot") || !doc["projectRoot"].IsString() ||
            !ResolvePackageDirectory(config_dir, "projectRoot", doc["projectRoot"].GetString(), _project_root_path))
            return false;
        if (!doc.HasMember("startupScene") || !doc["startupScene"].IsString() ||
            !ValidateStartupScene(doc["startupScene"].GetString(), _startup_scene_path))
            return false;

        if (!doc.HasMember("assetMode") || !doc["assetMode"].IsString() || StringView(doc["assetMode"].GetString(),
            doc["assetMode"].GetStringLength()) != "manifest_v1")
        {
            LOG_ERROR("player.json requires assetMode 'manifest_v1'");
            std::fprintf(stderr, "player.json requires assetMode 'manifest_v1'\n");
            return false;
        }
        {
            if (!doc.HasMember("manifest") || !doc["manifest"].IsString())
            {
                LOG_ERROR("manifest_v1 player config requires a manifest path");
                return false;
            }
            const WString manifest_relative = ToWChar(String(doc["manifest"].GetString(), doc["manifest"].GetStringLength()));
            const fs::path manifest_fs_path(manifest_relative);
            if (manifest_relative.empty() || manifest_fs_path.is_absolute() || manifest_fs_path.has_root_name() ||
                std::any_of(manifest_fs_path.begin(), manifest_fs_path.end(),
                            [](const fs::path &part) { return part == L".."; }))
            {
                LOG_ERROR("player manifest path must be package-relative without traversal");
                return false;
            }
            const WString manifest_path = PathUtils::FormatFilePath((config_dir / manifest_fs_path).wstring());
            const WString data_root = (config_dir / L"Data").wstring();
            String manifest_error;
            if (!Build::PackageManifestReader::Load(manifest_path, data_root, manifest, manifest_error, true))
            {
                std::fprintf(stderr, "Player manifest validation failed: %s\n", manifest_error.c_str());
                LOG_ERROR(L"Player manifest validation failed: {}", ToWChar(manifest_error));
                return false;
            }
            const auto startup = std::find_if(manifest._assets.begin(), manifest._assets.end(),
                                              [&manifest](const Build::PackageAssetRecord &asset)
            {
                return asset._guid == manifest._startup_scene_guid;
            });
            if (startup == manifest._assets.end() || !startup->_logical_path.starts_with(L"project://"))
            {
                LOG_ERROR("Player manifest startup scene is missing or not a project asset");
                return false;
            }
            _startup_scene_path = ToChar(startup->_logical_path);
            init_context._runtime_manifest_path = manifest_path;
            init_context._runtime_manifest = &manifest;
            init_context._runtime_manifest_data_root = data_root;
        }
        const WString engine_config_path = PathUtils::FormatFilePath((config_dir / L"EngineConfig.json").wstring());
        if (!FileManager::Exist(engine_config_path))
        {
            LOG_ERROR(L"Player engine config not found: {}", engine_config_path);
            return false;
        }
        Application::SetEngineConfigPath(engine_config_path);

        if (doc.HasMember("windowWidth") && doc["windowWidth"].IsUint())
            _window_width = doc["windowWidth"].GetUint();
        if (doc.HasMember("windowHeight") && doc["windowHeight"].IsUint())
            _window_height = doc["windowHeight"].GetUint();
        if (doc.HasMember("developmentMode") && doc["developmentMode"].IsBool())
            _development_mode = doc["developmentMode"].GetBool();

        LOG_INFO(L"Player engine root: {}", _engine_root_path);
        LOG_INFO(L"Player project root: {}", _project_root_path);
        LOG_INFO("Player startup scene: {}", _startup_scene_path);
        return true;
    }

    void PlayerApp::UpdateStreamingSource() const
    {
        auto &scenes = SceneManagement::SceneMgr::Get();
        if (auto *streaming = scenes.Streaming())
        {
            // Player deliberately uses the authored MainCamera, never an arbitrary camera or the world origin.
            auto *scene = scenes.ActiveScene();
            auto *camera = scene != nullptr ? scene->FindMainCamera() : nullptr;
            if (camera != nullptr)
                streaming->SetSourcePosition(camera->Position());
            else
                streaming->ClearSource();
        }
    }

    void PlayerApp::BindActiveSceneCamera() const
    {
        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (scene)
        {
            for (auto &camera_component: scene->GetRegister().View<ECS::CCamera>())
            {
                Render::Camera::sCurrent = &camera_component._camera;
                Render::Camera::sCurrent->OutputSize(static_cast<u16>(_window_width), static_cast<u16>(_window_height));
                Render::Camera::sCurrent->RecalculateMatrix(true);
                return;
            }
        }

        auto *fallback_camera = Render::Camera::GetDefaultCamera();
        fallback_camera->OutputSize(static_cast<u16>(_window_width), static_cast<u16>(_window_height));
        fallback_camera->RecalculateMatrix(true);
    }
}
