// M4 acceptance smoke: full Game HUD cooked manifest_v1 package, isolated runtime verification
// (with source Assets deleted), M4.C stress/reload/popup/error-path checks, and M4.D static vs dynamic perf baseline.

#include "Framework/Common/LogAppender.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetHandlers.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "BuildPipeline/BuildPipeline.h"
#include "BuildPipeline/PackageManifest.h"
#include "BuildPipeline/RuntimeSuite.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/KeyCode.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Script/ScriptSystem.h"
#include "Input/InputAction.h"
#include "Input/InputContext.h"
#include "Input/InputSystem.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Project/ProjectManager.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Texture.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/GameUI.h"
#include "UI/Style/UITheme.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"

#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <thread>

using namespace Ailu;

namespace
{
    namespace fs = std::filesystem;

    constexpr const char *kHudAssetGuidText = "6f1c0b7e-2a4d-4e0a-9d3b-9a8f2f6f1c01";
    constexpr const char *kHudAssetPath = "project://Widgets/MainHUD.alasset";
    constexpr const char *kSceneAssetGuidText = "1e5f0f2b-6c1a-4d7a-8f2e-3b9d6a4c5e02";
    constexpr const char *kSceneAssetPath = "project://Scenes/MainHUD.almap";
    constexpr const char *kHudTextureGuidText = "7c2b6f1d-8f4e-4c71-9d2a-5b8e3c1a6f03";
    constexpr const char *kHudTextureAssetPath = "project://Textures/HUDBox.alasset";
    constexpr const char *kPauseMenuGuidText = "2a8d6c4e-7b31-4f6a-9c02-6e5d4b3a1f04";
    constexpr const char *kPauseMenuPath = "project://Widgets/PauseMenu.alasset";
    constexpr const char *kHudScriptGuidText = "3b9e7d5f-8c42-4a7b-a1d3-7f6e5c4b2a05";
    constexpr const char *kHudScriptAssetPath = "project://Scripts/HUDController.alasset";

    void Trace(const fs::path &trace_path, const char *step)
    {
        std::ofstream out(trace_path, std::ios::app | std::ios::binary);
        out << step << '\n';
        out.flush();
        std::cout << "[M4] " << step << '\n';
    }

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    bool PathWithin(const fs::path &path, const fs::path &root)
    {
        const WString prefix = root.generic_wstring() + L"/";
        const WString value = path.generic_wstring();
        return value.size() > prefix.size() && _wcsnicmp(value.c_str(), prefix.c_str(), prefix.size()) == 0;
    }

    void RequireNoReparse(const fs::path &path)
    {
        for (auto current = path; !current.empty();)
        {
            const DWORD attributes = GetFileAttributesW(current.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES)
            {
                const DWORD error = GetLastError();
                Require(error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND, "inspect fixture path attributes");
            }
            else
            {
                Require((attributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0u, "fixture paths cannot traverse reparse points");
            }
            const auto parent = current.parent_path();
            if (parent == current)
            {
                break;
            }
            current = parent;
        }
    }

    void ValidateFixturePaths(fs::path &artifact_root, fs::path &suite_root, bool verify, Build::RuntimeSuite &suite)
    {
        Require(artifact_root.is_absolute() && suite_root.is_absolute(), "explicit absolute output and runtime-suite paths are required");
        artifact_root = artifact_root.lexically_normal();
        suite_root = suite_root.lexically_normal();
        RequireNoReparse(artifact_root);
        RequireNoReparse(suite_root);
        artifact_root = fs::weakly_canonical(artifact_root);
        suite_root = fs::canonical(suite_root);
        const fs::path task_root = L"F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204";
        Require(PathWithin(artifact_root, task_root / "native-ui") || PathWithin(artifact_root, task_root / "integration-shared"),
                "output must be a task-local run directory in this suite");
        Require(_wcsicmp(artifact_root.c_str(), suite_root.c_str()) != 0 &&
                    !PathWithin(artifact_root, suite_root) && !PathWithin(suite_root, artifact_root), "runtime suite and output cannot overlap");
        Require(verify ? fs::is_directory(artifact_root) : !fs::exists(artifact_root), "verify requires an existing run; package requires a fresh run");
        String error;
        const bool loaded = Build::RuntimeSuiteReader::Load((suite_root / "RuntimeSuite.json").wstring(), suite, error);
        Require(loaded, error.c_str());
        RequireNoReparse(suite_root / "EngineConfig.json");
        Require(fs::is_regular_file(suite_root / "EngineConfig.json"), "official runtime suite EngineConfig is required");
    }

    void CopyRuntimeSuite(const fs::path &source, const fs::path &destination, const Build::RuntimeSuite &expected)
    {
        const String config_hash = Build::RuntimeSuiteReader::Sha256File((source / "EngineConfig.json").wstring());
        Require(!config_hash.empty(), "hash official suite EngineConfig");
        for (const auto &file : expected._files)
        {
            const auto relative = fs::u8path(file._path);
            RequireNoReparse(source / relative);
            fs::create_directories((destination / relative).parent_path());
            fs::copy_file(source / relative, destination / relative);
        }
        fs::copy_file(source / "RuntimeSuite.json", destination / "RuntimeSuite.json");
        fs::copy_file(source / "EngineConfig.json", destination / "EngineConfig.json");
        Build::RuntimeSuite copied, original;
        String error;
        const bool copied_valid = Build::RuntimeSuiteReader::Load((destination / "RuntimeSuite.json").wstring(), copied, error);
        Require(copied_valid, error.c_str());
        const bool original_valid = Build::RuntimeSuiteReader::Load((source / "RuntimeSuite.json").wstring(), original, error);
        Require(original_valid, error.c_str());
        Require(copied._suite_id == expected._suite_id && original._suite_id == expected._suite_id, "runtime suite copy keeps exact provenance");
        Require(Build::RuntimeSuiteReader::Sha256File((source / "EngineConfig.json").wstring()) == config_hash &&
                    Build::RuntimeSuiteReader::Sha256File((destination / "EngineConfig.json").wstring()) == config_hash,
                "runtime suite EngineConfig copy is byte exact");
    }

    void WriteTextFile(const fs::path &path, const std::string &text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
        Require(output.good(), "write fixture text file");
    }

    template<typename TDocument>
    void SaveDocument(const fs::path &path, TDocument &document)
    {
        fs::create_directories(path.parent_path());
        JsonArchive archive;
        if constexpr (Serializable<TDocument>)
        {
            document.Serialize(archive);
        }
        else
        {
            for (const auto &property : document.GetType()->GetProperties())
                property.Serialize(&document, archive);
        }
        Require(archive.Save(path.wstring()), "save fixture document");
    }

    UI::Button *AddHudButton(UI::Canvas *root, const String &name, const String &label, Vector2f position, Vector2f size)
    {
        auto *button = root->AddChild<UI::Button>(label);
        button->Name(name);
        button->GetSlotAs<UI::CanvasSlot>().Position(position).Size(size);
        return button;
    }

    Ref<WidgetAsset> BuildMainHudAsset()
    {
        auto asset = MakeRef<WidgetAsset>("MainHUD");
        asset->SetDesignSize({1280.0f, 720.0f});

        auto root = MakeRef<UI::Canvas>();
        root->Name("RootCanvas");

        auto *panel = root->AddChild<UI::Border>();
        panel->Name("Panel");
        panel->GetSlotAs<UI::CanvasSlot>().Position({24.0f, 24.0f}).Size({420.0f, 196.0f});
        panel->_bg_color = Color(0.05f, 0.06f, 0.08f, 0.90f);
        panel->_border_color = Color(0.18f, 0.22f, 0.28f, 1.0f);
        panel->Thickness(1.5f);
        panel->SetHitTestVisible(false);

        auto *progress = root->AddChild<UI::ProgressBar>();
        progress->Name("HealthBar");
        progress->GetSlotAs<UI::CanvasSlot>().Position({40.0f, 40.0f}).Size({260.0f, 28.0f});
        progress->_background._type = UI::EUIBrushType::kColor;
        progress->_background._tint = Color(0.10f, 0.11f, 0.13f, 1.0f);
        progress->_fill._type = UI::EUIBrushType::kColor;
        progress->_fill._tint = Color(0.84f, 0.20f, 0.20f, 1.0f);
        progress->_corner_radius = Vector4f(4.0f, 4.0f, 4.0f, 4.0f);

        auto *skill_icon = root->AddChild<UI::Image>();
        skill_icon->Name("SkillIcon");
        skill_icon->GetSlotAs<UI::CanvasSlot>().Position({316.0f, 40.0f}).Size({44.0f, 44.0f});
        skill_icon->_tint_color = Colors::kRed;
        skill_icon->_texture_guid = kHudTextureGuidText;

        auto *health_text = root->AddChild<UI::Text>("100 / 100");
        health_text->Name("HealthText");
        health_text->FontSize(22.0f);
        health_text->GetSlotAs<UI::CanvasSlot>().Position({40.0f, 80.0f}).Size({240.0f, 32.0f});

        auto *ammo_text = root->AddChild<UI::Text>("120 / 120");
        ammo_text->Name("AmmoText");
        ammo_text->FontSize(20.0f);
        ammo_text->GetSlotAs<UI::CanvasSlot>().Position({40.0f, 114.0f}).Size({240.0f, 28.0f});

        AddHudButton(root.get(), "PauseButton", "Pause", {40.0f, 154.0f}, {88.0f, 42.0f});
        AddHudButton(root.get(), "HurtButton", "Hurt", {138.0f, 154.0f}, {88.0f, 42.0f});
        AddHudButton(root.get(), "HealButton", "Heal", {236.0f, 154.0f}, {88.0f, 42.0f});
        AddHudButton(root.get(), "FireButton", "Fire", {334.0f, 154.0f}, {88.0f, 42.0f});

        asset->SetRoot(root);
        return asset;
    }

    Ref<WidgetAsset> BuildPauseMenuAsset()
    {
        auto asset = MakeRef<WidgetAsset>("PauseMenu");
        asset->SetDesignSize({1280.0f, 720.0f});

        auto root = MakeRef<UI::Canvas>();
        root->Name("RootCanvas");

        auto *panel = root->AddChild<UI::Border>();
        panel->Name("PausePanel");
        panel->GetSlotAs<UI::CanvasSlot>().Position({440.0f, 220.0f}).Size({400.0f, 220.0f});
        panel->_bg_color = Color(0.06f, 0.07f, 0.10f, 0.96f);
        panel->_border_color = Color(0.26f, 0.30f, 0.38f, 1.0f);
        panel->Thickness(2.0f);
        panel->SetHitTestVisible(false);

        auto *title = root->AddChild<UI::Text>("Paused");
        title->Name("PausedText");
        title->FontSize(28.0f);
        title->GetSlotAs<UI::CanvasSlot>().Position({470.0f, 246.0f}).Size({340.0f, 44.0f});

        AddHudButton(root.get(), "ResumeButton", "Resume", {470.0f, 340.0f}, {150.0f, 44.0f});
        AddHudButton(root.get(), "ExitButton", "Exit", {640.0f, 340.0f}, {150.0f, 44.0f});

        asset->SetRoot(root);
        return asset;
    }

    void WriteWidgetDocument(const fs::path &path, const Ref<WidgetAsset> &widget, const char *guid, const char *name)
    {
        WidgetAssetDocument doc;
        doc._header._format_version = 1u;
        doc._header._guid = guid;
        doc._header._asset_type = "Ailu::WidgetAsset";
        doc._header._asset_name = name;
        doc._design_size = widget->DesignSize();
        doc._root = widget->RootRef();
        SaveDocument(path, doc);
    }

    void WriteBuildProfiles(const fs::path &project_root, bool include_pause_menu)
    {
        const String additional = include_pause_menu ? (String("\"") + kPauseMenuGuidText + "\"") : String("");
        WriteTextFile(project_root / "Config/BuildProfiles.json",
                      String(R"({"version":1,"profiles":{"windows_development":{"platform":"windows_x64","configuration":"development","scenes":[")") +
                          kSceneAssetPath + R"("],"additionalAssets":[)" + additional +
                          R"(],"dynamicReferencePolicy":"warn","packageFormat":"loose"}}})");
    }

    void CreateSourceProjectFixture(const fs::path &project_root, const fs::path &engine_res_root)
    {
        fs::create_directories(project_root / "Assets/Scenes");
        fs::create_directories(project_root / "Assets/Widgets");
        fs::create_directories(project_root / "Assets/Textures");
        fs::create_directories(project_root / "Assets/Scripts");
        fs::create_directories(project_root / "Config");
        fs::create_directories(project_root / "Library");

        WriteTextFile(project_root / "GameUIM4.ailuproject",
                      String(R"({"_file_version":1,"_project_name":"GameUIM4","_project_guid":"2d7f1a44-58d1-4bf1-9c25-7a52f67c31e9","_startup_scene":")") +
                          kSceneAssetPath + R"(","_build_directory":"Build"})");

        const fs::path icon_source = engine_res_root / "Icons/file.png";
        Require(fs::exists(icon_source), "Engine/Res/Icons/file.png exists for texture fixture");
        fs::copy_file(icon_source, project_root / "Assets/Textures/HUDBox.png", fs::copy_options::overwrite_existing);
        WriteTextFile(project_root / "Assets/Textures/HUDBox.alasset",
                      String(R"({"_header":{"_format_version":1,"_guid":")") + kHudTextureGuidText +
                          R"(","_asset_type":"Ailu::Render::Texture2D","_asset_name":"HUDBox","_dependencies":[]},"_file":"HUDBox.png","_import_setting":{"_content":"kColor","_is_srgb":true,"_generate_mipmap":true,"_is_readable":false,"_max_size":"k2048x2048","_compression":"kNone","_compression_quality":"kFast"}})");

        const Ref<WidgetAsset> main_hud = BuildMainHudAsset();
        const Ref<WidgetAsset> pause_menu = BuildPauseMenuAsset();
        WriteWidgetDocument(project_root / "Assets/Widgets/MainHUD.alasset", main_hud, kHudAssetGuidText, "MainHUD");
        WriteWidgetDocument(project_root / "Assets/Widgets/PauseMenu.alasset", pause_menu, kPauseMenuGuidText, "PauseMenu");

        WriteTextFile(project_root / "Assets/Scripts/HUDController.lua", R"LUA(
local HUDController = {}

local kMaxHealth = 100
local kMaxAmmo = 120
local kDamagePerHit = 15

function HUDController:on_create()
    self.bound = false
    self.pause_menu = nil
    self.health = 75
    self.ammo = 42
    reg_hud_exit_requested = false
    reg_hud_gameplay_ticks = 0
end

function HUDController:on_reload()
    self.bound = false
    self.pause_menu = nil
    self.health = 75
    self.ammo = 42
    reg_hud_exit_requested = false
    self:bind_if_ready()
end

function HUDController:refresh()
    if not self.hud or not self.hud:is_valid() then return end
    self.health_text:set_text(string.format("%d / %d", self.health, kMaxHealth))
    self.ammo_text:set_text(string.format("%d / %d", self.ammo, kMaxAmmo))
    self.health_bar:set_value(self.health / kMaxHealth)
end

function HUDController:bind_if_ready()
    if self.bound then return true end
    local hud = ui.get_scene_hud()
    if not hud:is_valid() then return false end
    self.hud = hud
    self.health_text = hud:find_text("HealthText")
    self.ammo_text = hud:find_text("AmmoText")
    self.health_bar = hud:find_progress_bar("HealthBar")
    self.pause_button = hud:find_button("PauseButton")
    self.hurt_button = hud:find_button("HurtButton")
    self.heal_button = hud:find_button("HealButton")
    self.fire_button = hud:find_button("FireButton")
    if not self.health_text:is_valid() or not self.ammo_text:is_valid() or
       not self.health_bar:is_valid() or not self.pause_button:is_valid() or
       not self.hurt_button:is_valid() or not self.heal_button:is_valid() or
       not self.fire_button:is_valid() then
        return false
    end
    self:refresh()
    -- Deliberately dynamic legacy warn-profile fixture: additionalAssets must supply this menu.
    local menu_path = "project://Widgets/PauseMenu.alasset"
    self.pause_menu = ui.create_widget(menu_path)
    if self.pause_menu:is_valid() then
        self.pause_menu:set_blocking(true)
        self.pause_menu:show(false)
        self.pause_menu:on_cancel(function()
            if self.pause_menu:is_valid() then self.pause_menu:show(false) end
        end)
        local resume = self.pause_menu:find_button("ResumeButton")
        if resume:is_valid() then
            resume:on_click(function()
                if self.pause_menu:is_valid() then self.pause_menu:show(false) end
            end)
        end
        local exit_btn = self.pause_menu:find_button("ExitButton")
        if exit_btn:is_valid() then
            exit_btn:on_click(function()
                reg_hud_exit_requested = true
                if self.pause_menu:is_valid() then self.pause_menu:show(false) end
            end)
        end
    end
    self.pause_button:on_click(function()
        if self.pause_menu:is_valid() then
            self.pause_menu:show(true)
            self.pause_menu:focus("ResumeButton")
        end
    end)
    self.hurt_button:on_click(function()
        self.health = math.max(0, self.health - kDamagePerHit)
        self:refresh()
    end)
    self.heal_button:on_click(function()
        self.health = math.min(kMaxHealth, self.health + kDamagePerHit)
        self:refresh()
    end)
    self.fire_button:on_click(function()
        self.ammo = math.max(0, self.ammo - 1)
        self:refresh()
    end)
    self.bound = true
    return true
end

function HUDController:on_update(dt)
    self:bind_if_ready()
    if self.pause_menu and self.pause_menu:is_valid() and self.pause_menu:is_visible() then
        return
    end
    reg_hud_gameplay_ticks = (reg_hud_gameplay_ticks or 0) + 1
end

function HUDController:on_destroy()
    if self.pause_menu and self.pause_menu:is_valid() then
        self.pause_menu:destroy()
    end
end

return HUDController
)LUA");
        WriteTextFile(project_root / "Assets/Scripts/HUDController.alasset",
                      String(R"({"_header":{"_format_version":1,"_guid":")") + kHudScriptGuidText +
                          R"(","_asset_type":"Ailu::ScriptAsset","_asset_name":"HUDController","_dependencies":[]},"_file":"HUDController.lua"})");

        SceneManagement::Scene scene("MainHUD", false);
        auto &reg = scene.GetRegister();
        const ECS::Entity env_entity = scene.AddObject("Environment", Guid::Generate());
        auto &env = reg.AddComponent<ECS::EnvironmentComponent>(env_entity);
        env._source = ECS::EEnvironmentSource::kProceduralSky;
        env._procedural_sky._sky_color = Color(0.04f, 0.08f, 0.14f, 1.0f);
        env._procedural_sky._ground_color = Color(0.02f, 0.03f, 0.05f, 1.0f);

        const ECS::Entity cam_entity = scene.AddObject("MainCamera", Guid::Generate());
        reg.GetComponent<ECS::TagComponent>(cam_entity)->_tag = "MainCamera";
        auto &cam_comp = reg.AddComponent<ECS::CCamera>(cam_entity);
        cam_comp._camera.Type(Render::ECameraType::kPerspective);
        cam_comp._camera.Position(Vector3f(0.0f, 1.0f, -5.0f));
        cam_comp._camera.OutputSize(1280u, 720u);
        cam_comp._camera.RecalculateMatrix(true);

        const ECS::Entity ctrl_entity = scene.AddObject("HUDController", Guid::Generate());
        reg.AddComponent<ECS::ScriptComponent>(ctrl_entity)._script_asset = Guid(kHudScriptGuidText);

        SceneAssetDocument scene_doc;
        scene_doc._header._format_version = 1u;
        scene_doc._header._guid = kSceneAssetGuidText;
        scene_doc._header._asset_type = "Ailu::SceneManagement::Scene";
        scene_doc._header._asset_name = "MainHUD";
        scene_doc._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        scene_doc._game_ui_asset_guid = kHudAssetGuidText;
        for (auto entity : reg.EntityView<ECS::TagComponent>())
        {
            if (!scene.IsSceneRoot(entity))
                scene_doc._entities.push_back(SceneManagement::EntitySerializer::BuildEntityDocument(scene, entity));
        }
        SaveDocument(project_root / "Assets/Scenes/MainHUD.almap", scene_doc);

        WriteTextFile(project_root / "Library/AssetDatabase.json",
                      String(R"({"assets":[
            {"guid":")") + kSceneAssetGuidText + R"(","path":")" + kSceneAssetPath + R"(","type":"Ailu::SceneManagement::Scene"},
            {"guid":")" + kHudAssetGuidText + R"(","path":")" + kHudAssetPath + R"(","type":"Ailu::WidgetAsset"},
            {"guid":")" + kPauseMenuGuidText + R"(","path":")" + kPauseMenuPath + R"(","type":"Ailu::WidgetAsset"},
            {"guid":")" + kHudTextureGuidText + R"(","path":")" + kHudTextureAssetPath + R"(","type":"Ailu::Render::Texture2D"},
            {"guid":")" + kHudScriptGuidText + R"(","path":")" + kHudScriptAssetPath + R"(","type":"Ailu::ScriptAsset"}
        ]})");
    }

    class M4AcceptancePipeline final : public Render::RenderPipeline
    {
    };

    class M4AcceptanceApplication final : public Application
    {
    public:
        void StepFrame(f32 dt)
        {
            BeginFrame();
            InputRouteState::Get().BeginFrame();
            UpdateInputAndEvents(dt);
            UpdateResources(dt);
            UpdateLayers(dt);
            UpdateScenes(dt);
            PrepareRender();
            RenderFrame();
            RenderEditor();
            PresentFrame();
            EndFrame();
        }
    };

    void ClickWidgetElement(UI::Widget *widget, UI::UIElement *element)
    {
        Require(widget != nullptr && element != nullptr, "click target exists");
        std::this_thread::sleep_for(std::chrono::milliseconds(420));
        const Vector4f rect = element->GetArrangeRect();
        const Vector2f local_point{rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f};
        const Vector2f point = widget->LocalToWindowPosition(local_point);
        UI::UIEvent down{};
        down._type = UI::UIEvent::EType::kMouseDown;
        down._mouse_position = point;
        down._key_code = EKey::kLBUTTON;
        widget->OnEvent(down);
        UI::UIEvent up = down;
        up._type = UI::UIEvent::EType::kMouseUp;
        widget->OnEvent(up);
    }

    bool CaptureAndVerifyNonBlankPng(Render::RenderTexture *game_output, const fs::path &capture_dir, const String &prefix)
    {
        Render::GraphicsContext::Get().WaitForGpu();
        auto cmd = Render::CommandBufferPool::Get("GameUIM4Capture");
        Render::ImageCaptureTextureDesc source;
        source._debug_name = "GameViewOutput";
        source._has_explicit_restore_state = true;
        source._restore_state = Render::EResourceState::kRenderTarget;
        Render::ImageCaptureSequenceDesc sequence;
        sequence._output_directory = capture_dir.wstring();
        sequence._file_prefix = prefix;
        sequence._output_format = Render::EImageCaptureOutputFormat::kPng;
        sequence._tone_map_hdr = false;
        const auto session = Render::ImageCaptureService::CaptureOnce(*cmd, game_output, source, sequence);
        Render::GraphicsContext::Get().ExecuteCommandBufferSync(cmd);
        Render::CommandBufferPool::Release(cmd);
        Render::GraphicsContext::Get().WaitForGpu();
        for (u32 attempt = 0u; attempt < 1000u; ++attempt)
        {
            Render::ImageCaptureService::Tick();
            const auto status = Render::ImageCaptureService::GetStatus(session);
            if (status._state == Render::EImageCaptureState::kFailed)
                return false;
            if (status._state == Render::EImageCaptureState::kCompleted && status._completed_frame_count > 0u)
            {
                for (const auto &entry : fs::recursive_directory_iterator(capture_dir))
                {
                    if (entry.is_regular_file() && entry.path().extension() == L".png" &&
                        entry.file_size() > 0u)
                    {
                        return true;
                    }
                }
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }

    struct PerfSummary
    {
        double _mean_frame_ms = 0.0;
        double _p95_frame_ms = 0.0;
        double _mean_paint_build_ms = 0.0;
        double _mean_gpu_upload_ms = 0.0;
        double _mean_submit_ms = 0.0;
        double _mean_draw_calls = 0.0;
        double _mean_draw_nodes = 0.0;
        double _mean_uploaded_bytes = 0.0;
        double _mean_update_executed = 0.0;
        double _mean_update_skipped = 0.0;
        double _mean_cache_hits = 0.0;
        double _mean_cache_misses = 0.0;
        u64 _resident_rt_bytes = 0u;
    };

    PerfSummary MeasureHudPerformance(M4AcceptanceApplication &app, UI::GameUIService &service,
                                      UI::GameUIHandle hud_handle, bool dynamic_updates,
                                      u32 warmup_frames, u32 sample_frames, const fs::path &csv_path,
                                      const char *mode_label, bool append_csv)
    {
        UI::Widget *hud_widget = service.GetWidget(hud_handle);
        Require(hud_widget != nullptr, "perf target HUD widget resolves");
        hud_widget->SetUpdateMode(dynamic_updates ? UI::EWidgetUpdateMode::kEveryFrame : UI::EWidgetUpdateMode::kOnDemand);

        const UI::GameUIElementHandle health_text = service.FindElementHandleByName(hud_handle, "HealthText", nullptr);
        const UI::GameUIElementHandle ammo_text = service.FindElementHandleByName(hud_handle, "AmmoText", nullptr);
        const UI::GameUIElementHandle health_bar = service.FindElementHandleByName(hud_handle, "HealthBar", nullptr);
        Require(health_text.IsValid() && ammo_text.IsValid() && health_bar.IsValid(), "perf HUD elements resolve");

        for (u32 i = 0u; i < warmup_frames; ++i)
            app.StepFrame(1.0f / 60.0f);

        Vector<double> frame_ms;
        frame_ms.reserve(sample_frames);
        Vector<UI::UIRenderStats> stats_samples;
        stats_samples.reserve(sample_frames);

        for (u32 i = 0u; i < sample_frames; ++i)
        {
            if (dynamic_updates)
            {
                const u32 hp = 20u + (i % 81u);
                const u32 ammo = 10u + (i % 111u);
                service.SetText(health_text._widget, health_text._element, std::format("{} / 100", hp));
                service.SetText(ammo_text._widget, ammo_text._element, std::format("{} / 120", ammo));
                service.SetProgress(health_bar._widget, health_bar._element, static_cast<f32>(hp) / 100.0f);
            }
            const auto t0 = std::chrono::steady_clock::now();
            app.StepFrame(1.0f / 60.0f);
            const auto t1 = std::chrono::steady_clock::now();
            frame_ms.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
            stats_samples.push_back(UI::UIRenderer::Get()->GetFrameStats());
        }

        std::ofstream csv(csv_path, std::ios::binary | (append_csv ? std::ios::app : std::ios::trunc));
        if (!append_csv)
        {
            csv << "mode,sample_index,frame_ms,update_executed,update_skipped,draw_nodes,draw_calls,uploaded_bytes,"
                   "cache_hits,cache_misses,paint_build_ms,gpu_upload_ms,submit_ms,resident_rt_bytes\n";
        }
        PerfSummary summary;
        for (u32 i = 0u; i < sample_frames; ++i)
        {
            const auto &s = stats_samples[i];
            csv << mode_label << ',' << i << ',' << frame_ms[i] << ','
                << s._ui_widget_update_executed_count << ',' << s._ui_widget_update_skipped_count << ','
                << s._ui_draw_node_count << ',' << s._ui_draw_call_count << ',' << s._ui_uploaded_bytes << ','
                << s._ui_cache_hit_count << ',' << s._ui_cache_miss_count << ','
                << s._ui_paint_build_time << ',' << s._ui_gpu_upload_time << ',' << s._ui_submit_time << ','
                << s._ui_texture_cache_resident_bytes << '\n';
            summary._mean_frame_ms += frame_ms[i];
            summary._mean_paint_build_ms += s._ui_paint_build_time;
            summary._mean_gpu_upload_ms += s._ui_gpu_upload_time;
            summary._mean_submit_ms += s._ui_submit_time;
            summary._mean_draw_calls += static_cast<double>(s._ui_draw_call_count);
            summary._mean_draw_nodes += static_cast<double>(s._ui_draw_node_count);
            summary._mean_uploaded_bytes += static_cast<double>(s._ui_uploaded_bytes);
            summary._mean_update_executed += static_cast<double>(s._ui_widget_update_executed_count);
            summary._mean_update_skipped += static_cast<double>(s._ui_widget_update_skipped_count);
            summary._mean_cache_hits += static_cast<double>(s._ui_cache_hit_count);
            summary._mean_cache_misses += static_cast<double>(s._ui_cache_miss_count);
            summary._resident_rt_bytes = std::max(summary._resident_rt_bytes, s._ui_texture_cache_resident_bytes);
        }
        const double inv_n = 1.0 / static_cast<double>(sample_frames);
        summary._mean_frame_ms *= inv_n;
        summary._mean_paint_build_ms *= inv_n;
        summary._mean_gpu_upload_ms *= inv_n;
        summary._mean_submit_ms *= inv_n;
        summary._mean_draw_calls *= inv_n;
        summary._mean_draw_nodes *= inv_n;
        summary._mean_uploaded_bytes *= inv_n;
        summary._mean_update_executed *= inv_n;
        summary._mean_update_skipped *= inv_n;
        summary._mean_cache_hits *= inv_n;
        summary._mean_cache_misses *= inv_n;

        std::sort(frame_ms.begin(), frame_ms.end());
        const size_t p95_idx = std::min(frame_ms.size() - 1u, static_cast<size_t>(std::ceil(frame_ms.size() * 0.95) - 1.0));
        summary._p95_frame_ms = frame_ms[p95_idx];
        return summary;
    }
    int RunChildStage(const wchar_t *exe_path, const wchar_t *mode_flag, const fs::path &artifact_root, bool no_image_capture,
                      bool preserve_editor_fixture, const fs::path &runtime_suite)
    {
        WString cmd = L"\"" + WString(exe_path) + L"\" " + mode_flag + L" \"" + artifact_root.wstring() + L"\"";
        cmd += L" --runtime-suite \"" + runtime_suite.wstring() + L"\"";
        if (no_image_capture)
            cmd += L" --no-image-capture";
        if (preserve_editor_fixture && WString(mode_flag) == L"--package")
            cmd += L" --preserve-editor-fixture";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags |= STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
            return 1;
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD exit_code = 1;
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return static_cast<int>(exit_code);
    }
}// namespace

int wmain(int argc, wchar_t **argv)
{
    WString mode = L"--all";
    fs::path artifact_root, runtime_suite_root;
    Build::RuntimeSuite runtime_suite;
    bool no_image_capture = false;
    bool preserve_editor_fixture = false;
    Vector<WString> arguments;
    for (int index = 1; index < argc; ++index)
    {
        if (WString(argv[index]) == L"--no-image-capture")
            no_image_capture = true;
        else if (WString(argv[index]) == L"--preserve-editor-fixture")
            preserve_editor_fixture = true;
        else if (WString(argv[index]) == L"--runtime-suite")
        {
            if (++index >= argc || !runtime_suite_root.empty())
            {
                return 2;
            }
            runtime_suite_root = fs::path(argv[index]);
        }
        else
            arguments.emplace_back(argv[index]);
    }
    if (arguments.size() == 2u && (arguments[0] == L"--package" || arguments[0] == L"--verify"))
    {
        mode = arguments[0];
        artifact_root = fs::path(arguments[1]);
    }
    else if (arguments.size() == 1u)
    {
        artifact_root = fs::path(arguments[0]);
    }
    else
    {
        return 2;
    }
    try
    {
        ValidateFixturePaths(artifact_root, runtime_suite_root, mode == L"--verify", runtime_suite);
    }
    catch (const std::exception &error)
    {
        std::cerr << "Invalid M4 fixture input: " << error.what() << '\n';
        return 2;
    }

    if (mode == L"--all")
    {
        const int pkg_res = RunChildStage(argv[0], L"--package", artifact_root, no_image_capture, preserve_editor_fixture, runtime_suite_root);
        if (pkg_res != 0)
            return pkg_res;
        return RunChildStage(argv[0], L"--verify", artifact_root, no_image_capture, false, runtime_suite_root);
    }

    const fs::path source_project = artifact_root / "SourceProject";
    const fs::path staging_bin = artifact_root / "StagingBin";
    const fs::path package_out = artifact_root / "PackageOut";
    const fs::path user_data_dir = artifact_root / "UserData";
    const fs::path capture_dir = artifact_root / "capture";
    const fs::path perf_dir = artifact_root / "perf";
    const fs::path config_path = artifact_root / "EngineConfig.json";
    const fs::path trace_path = artifact_root / "m4_trace.log";
    const fs::path cooked_package_dir = package_out;

    if (mode == L"--package")
    {
        fs::create_directories(source_project);
        fs::create_directories(staging_bin);
        fs::create_directories(package_out);
        fs::create_directories(user_data_dir);
        fs::create_directories(capture_dir);
        fs::create_directories(perf_dir);

        WriteTextFile(config_path,
                      R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,"isMultiThreadRender":false,"enable_graphics_job":false,"_enable_d3d12_debug_layer":true,"_enable_rdc":false,"_enable_pix":false})");
    }

    const fs::path ailu_root = fs::path(Application::GetAiluRoot());
    const fs::path engine_res_root = ailu_root / "Engine/Res";

    fs::current_path(artifact_root);
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    LogMgr::Init();
    LogMgr::Get().AddAppender(new ConsoleAppender);
    if (no_image_capture)
        Trace(trace_path, "image capture disabled by --no-image-capture; non-image checks remain enabled");

    if (mode == L"--package")
    {
        Trace(trace_path, "start package stage");
        Enum::InitTypeInfo();
        Allocator::Init();
        TimeMgr::Init();
        TimeMgr::Get().Initialize();
        ProjectManager::Init();
        int pkg_exit = 0;
        try
        {
            {
                AssetSystem resources;
                CreateSourceProjectFixture(source_project, engine_res_root);
            }
            Trace(trace_path, "source fixture created");
            CopyRuntimeSuite(runtime_suite_root, staging_bin, runtime_suite);
            Trace(trace_path, "validated and copied exact official runtime suite");

            // 1. Negative test: PauseMenu missing from additionalAssets must omit it from manifest_v1.
            WriteBuildProfiles(source_project, false);
            Build::PackageBuildRequest missing_req;
            missing_req._project_file_path = (source_project / "GameUIM4.ailuproject").wstring();
            missing_req._profile_name = "windows_development";
            missing_req._engine_asset_root = engine_res_root.wstring();
            missing_req._player_path = (staging_bin / fs::u8path(runtime_suite._player_path)).wstring();
            missing_req._engine_config_path = (staging_bin / "EngineConfig.json").wstring();
            missing_req._output_directory = package_out.wstring();
            missing_req._build_id = "missing_menu";
            const auto missing_pkg = Build::PackageBuilder::Execute(missing_req);
            if (!missing_pkg._success)
            {
                for (const auto &d : missing_pkg._diagnostics)
                    std::cerr << "[PackageDiag] " << d._code << ": " << d._message << '\n';
            }
            Require(missing_pkg._success, "build without additionalAssets still builds static closure");
            const auto dynamic_warning = [](const Build::BuildDiagnostic &diagnostic)
            {
                return diagnostic._code == "DYNAMIC_REF_NOT_DECLARED" && diagnostic._severity == Build::EBuildDiagnosticSeverity::kWarning;
            };
            Require(std::any_of(missing_pkg._diagnostics.begin(), missing_pkg._diagnostics.end(), dynamic_warning),
                    "legacy dynamic menu fixture explicitly reports warn-policy unresolved resource");
            Build::PackageManifest missing_manifest;
            String manifest_err;
            Require(Build::PackageManifestReader::Load(missing_pkg._manifest_path,
                                                       (fs::path(missing_pkg._package_path) / "Data").wstring(),
                                                       missing_manifest, manifest_err),
                    "missing-menu manifest loads");
            const auto pause_absent = std::none_of(missing_manifest._assets.begin(), missing_manifest._assets.end(),
                                                   [](const auto &rec) { return rec._guid == Guid(kPauseMenuGuidText); });
            Require(pause_absent, "omitting additionalAssets excludes dynamic PauseMenu from manifest");

            // 2. Positive test: PauseMenu included via additionalAssets -> full cooked manifest_v1 closure.
            WriteBuildProfiles(source_project, true);
            Build::PackageBuildRequest cooked_req = missing_req;
            cooked_req._build_id = "cooked_m4";
            const auto cooked_pkg = Build::PackageBuilder::Execute(cooked_req);
            if (!cooked_pkg._success)
            {
                for (const auto &d : cooked_pkg._diagnostics)
                    std::cerr << "[PackageDiag] " << d._code << ": " << d._message << '\n';
            }
            Require(cooked_pkg._success, "cooked M4 package build succeeds");
            Require(std::any_of(cooked_pkg._diagnostics.begin(), cooked_pkg._diagnostics.end(), dynamic_warning),
                    "additionalAssets supplements the dynamic menu but does not claim a closed script");
            const fs::path cooked_data_dir = fs::path(cooked_pkg._package_path) / "Data";

            Build::PackageManifest cooked_manifest;
            Require(Build::PackageManifestReader::Load(cooked_pkg._manifest_path, cooked_data_dir.wstring(),
                                                       cooked_manifest, manifest_err),
                    "cooked M4 manifest verifies");
            auto has_asset = [&](const char *guid_str)
            {
                const Guid guid(guid_str);
                return std::any_of(cooked_manifest._assets.begin(), cooked_manifest._assets.end(),
                                   [&guid](const auto &rec) { return rec._guid == guid; });
            };
            Require(has_asset(kSceneAssetGuidText), "cooked manifest includes MainHUD scene");
            Require(has_asset(kHudAssetGuidText), "cooked manifest includes MainHUD widget");
            Require(has_asset(kPauseMenuGuidText), "cooked manifest includes PauseMenu via additionalAssets");
            Require(has_asset(kHudTextureGuidText), "cooked manifest includes HUDBox texture");
            Require(has_asset(kHudScriptGuidText), "cooked manifest includes HUDController script");
            Require(fs::exists(cooked_data_dir / "Cooked/project/Textures/HUDBox.alasset.artifact"),
                    "HUDBox texture is cooked as artifact");
            Require(!fs::exists(cooked_data_dir / "Project/Textures/HUDBox.png"),
                    "source HUDBox.png is excluded from cooked package");
            Require(fs::exists(cooked_data_dir / "Project/Scripts/HUDController.lua"),
                    "HUDController.lua sidecar is staged");

            if (preserve_editor_fixture)
            {
                const fs::path editor_fixture = artifact_root / "EditorSourceFixture";
                fs::create_directories(editor_fixture);
                for (const auto *directory : {"Assets", "Config"})
                    fs::copy(source_project / directory, editor_fixture / directory, fs::copy_options::recursive);
                fs::copy_file(source_project / "GameUIM4.ailuproject", editor_fixture / "GameUIM4.ailuproject");
                const fs::path asset_database = source_project / "Library/AssetDatabase.json";
                if (fs::exists(asset_database))
                {
                    fs::create_directories(editor_fixture / "Library");
                    fs::copy_file(asset_database, editor_fixture / "Library/AssetDatabase.json");
                }
                Trace(trace_path, "preserved source fixture in EditorSourceFixture for separate Editor image validation");
            }
            // 3. Delete SourceProject/Assets completely before booting packaged runtime!
            const auto source_assets = source_project / "Assets";
            RequireNoReparse(source_assets);
            Require(fs::is_directory(source_assets) && PathWithin(fs::canonical(source_assets), artifact_root),
                    "source Assets deletion stays inside the validated fresh run without reparse points");
            for (const auto &entry : fs::recursive_directory_iterator(source_assets))
            {
                RequireNoReparse(entry.path());
            }
            fs::remove_all(source_assets);
            Require(!fs::exists(source_project / "Assets"), "source Assets directory deleted before packaged run");
            Trace(trace_path, "package stage complete");
        }
        catch (const std::exception &error)
        {
            std::cerr << "GameUIM4AcceptanceSmoke failed during package stage: " << error.what() << '\n';
            pkg_exit = 1;
        }
        ProjectManager::Shutdown();
        TimeMgr::Get().Finalize();
        TimeMgr::Shutdown();
        Allocator::Shutdown();
        LogMgr::Shutdown();
        return pkg_exit;
    }

    int exit_code = 0;

    // Boot isolated cooked runtime (kPackagedPlayer + manifest_v1, hidden compat window).
    Trace(trace_path, "before app.Initialize");
    Application::SetEngineConfigPath(config_path.wstring());
    M4AcceptanceApplication app;
    {
        const fs::path data_root = cooked_package_dir / "Data";
        const fs::path manifest_path = data_root / "manifest.json";
        Build::PackageManifest manifest;
        String error;
        if (!Build::PackageManifestReader::Load(manifest_path.wstring(), data_root.wstring(), manifest, error, true))
        {
            std::cerr << "Runtime manifest validation failed: " << error << '\n';
            LogMgr::Shutdown();
            return 3;
        }
        ApplicationInitContext init;
        init._runtime_mode = EApplicationRuntimeMode::kPackagedPlayer;
        init._runtime_project_root = PathUtils::NormalizeDirectoryPath(cooked_package_dir.wstring());
        init._runtime_engine_root = PathUtils::NormalizeDirectoryPath((cooked_package_dir / "Data/Engine").wstring());
        init._runtime_asset_root = PathUtils::NormalizeDirectoryPath((cooked_package_dir / "Data/Project").wstring());
        init._runtime_user_data_root = PathUtils::NormalizeDirectoryPath(user_data_dir.wstring());
        init._runtime_startup_scene = L"project://Scenes/MainHUD.almap";
        init._enable_audio = false;
        init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
        ApplicationDesc desc;
        desc._window_width = desc._gameview_width = 1280u;
        desc._window_height = desc._gameview_height = 720u;
        // A child of the manifest file cannot be opened. A path-based reload would fail this boot.
        init._runtime_manifest_path = (manifest_path / "must-not-reopen").wstring();
        init._runtime_manifest_data_root = data_root.wstring();
        init._runtime_manifest = &manifest;
        if (app.Initialize(desc, init) != 0)
        {
            LogMgr::Shutdown();
            return 3;
        }
    }
    ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
    app.SetMultiThreadRendering(false);
    Trace(trace_path, "after app.Initialize");

    try
    {
        auto pipeline = MakeScope<M4AcceptancePipeline>();
        pipeline->SetWindowPresentation(true);
        Render::RenderPipeline::Register(pipeline.get());
        for (auto *feature : pipeline->GetRenderer()->GetFeatures())
            feature->SetActive(false);

        Trace(trace_path, "before OpenScene");
        auto scene = SceneManagement::SceneMgr::Get().OpenScene(kSceneAssetPath);
        Require(scene != nullptr, "cooked MainHUD scene opens from manifest_v1");
        Trace(trace_path, "after OpenScene");
        SceneManagement::SceneMgr::Get().EnterPlayMode();
        SceneManagement::SceneMgr::Get().Tick(0.0f);
        for (auto entity : scene->GetRegister().EntityView<ECS::CCamera>())
        {
            auto *cam_comp = scene->GetRegister().GetComponent<ECS::CCamera>(entity);
            Render::Camera::sCurrent = Render::Camera::sMain = Render::Camera::sScene = &cam_comp->_camera;
            cam_comp->_camera.OutputSize(1280u, 720u);
            cam_comp->_camera.RecalculateMatrix(true);
            break;
        }
        Require(Render::Camera::sCurrent != nullptr, "cooked scene camera resolved");

        for (u32 i = 0u; i < 4u; ++i)
            app.StepFrame(1.0f / 60.0f);

        auto *service = UI::GameUIService::Get();
        auto *script = ScriptSystem::TryGet();
        Require(service != nullptr && script != nullptr && script->IsEnabled(), "runtime services active");

        const UI::GameUIHandle hud_handle = service->GetSceneHudHandle();
        Require(hud_handle.IsValid(), "cooked MainHUD instantiated on play");
        UI::Widget *hud_widget = service->GetWidget(hud_handle);
        Require(hud_widget != nullptr, "cooked MainHUD widget resolves");

        String text;
        const UI::GameUIElementHandle health_text = service->FindElementHandleByName(hud_handle, "HealthText", nullptr);
        const UI::GameUIElementHandle ammo_text = service->FindElementHandleByName(hud_handle, "AmmoText", nullptr);
        const UI::GameUIElementHandle health_bar = service->FindElementHandleByName(hud_handle, "HealthBar", nullptr);
        auto *skill_icon = service->FindElementByName(hud_handle, "SkillIcon")->As<UI::Image>();
        Require(health_text.IsValid() && ammo_text.IsValid() && health_bar.IsValid() && skill_icon != nullptr,
                "cooked HUD elements resolve");
        Require(skill_icon->GetTexture() != nullptr, "cooked HUDBox texture artifact loaded onto SkillIcon");

        f32 bar_val = 0.0f;
        Require(service->GetText(hud_handle, health_text._element, text) && text == "75 / 100",
                "HUDController initializes HealthText to 75 / 100");
        Require(service->GetText(hud_handle, ammo_text._element, text) && text == "42 / 120",
                "HUDController initializes AmmoText to 42 / 120");
        Require(service->GetProgress(hud_handle, health_bar._element, bar_val) && NearbyEqual(bar_val, 0.75f),
                "HUDController initializes HealthBar to 0.75");

        // Drive Hurt / Fire / Pause via real click events in cooked runtime.
        ClickWidgetElement(hud_widget, service->FindElementByName(hud_handle, "HurtButton"));
        Require(service->GetText(hud_handle, health_text._element, text) && text == "60 / 100", "Hurt click updates HealthText");
        Require(service->GetProgress(hud_handle, health_bar._element, bar_val) && NearbyEqual(bar_val, 0.60f),
                "Hurt click updates HealthBar");
        ClickWidgetElement(hud_widget, service->FindElementByName(hud_handle, "FireButton"));
        Require(service->GetText(hud_handle, ammo_text._element, text) && text == "41 / 120", "Fire click updates AmmoText");

        app.StepFrame(1.0f / 60.0f);
        if (no_image_capture)
            Trace(trace_path, "after cooked HUD interaction; PNG capture skipped by --no-image-capture");
        else
        {
            Require(CaptureAndVerifyNonBlankPng(pipeline->GetGameViewOutput(), capture_dir, "cooked_hud_1280x720"),
                    "cooked GameViewOutput captured to PNG");
            Trace(trace_path, "after cooked HUD interaction & PNG capture");
        }

        // Open PauseMenu, verify blocking gameplay ticks stop, Tab/Enter triggers ExitButton.
        const i32 ticks_before_pause = script->GetGlobalInt("reg_hud_gameplay_ticks", 0);
        ClickWidgetElement(hud_widget, service->FindElementByName(hud_handle, "PauseButton"));
        app.StepFrame(1.0f / 60.0f);
        Require(service->IsGameplayInputBlocked(), "PauseMenu blocks gameplay input when open");
        const i32 ticks_during_pause = script->GetGlobalInt("reg_hud_gameplay_ticks", 0);
        app.StepFrame(1.0f / 60.0f);
        Require(script->GetGlobalInt("reg_hud_gameplay_ticks", 0) == ticks_during_pause && ticks_before_pause > 0,
                "gameplay ticks pause while PauseMenu is visible");

        UI::UIElement *focused = service->GetFocusedGameElement();
        Require(focused != nullptr && focused->Name() == "ResumeButton", "PauseMenu starts focused on ResumeButton");
        Require(service->HandleKeyPressed(static_cast<u32>(EKey::kTAB), app.GetWindowPtr()), "Tab moves focus in PauseMenu");
        focused = service->GetFocusedGameElement();
        Require(focused != nullptr && focused->Name() == "ExitButton", "Tab moves focus to ExitButton");
        Require(service->HandleKeyPressed(static_cast<u32>(EKey::kRETURN), app.GetWindowPtr()),
                "Enter submits ExitButton");
        Require(script->GetGlobalBool("reg_hud_exit_requested"), "ExitButton Lua callback executed");
        Require(!service->IsGameplayInputBlocked(), "closing PauseMenu restores gameplay input");

        // Re-open PauseMenu and verify Esc cancel closes it cleanly.
        ClickWidgetElement(hud_widget, service->FindElementByName(hud_handle, "PauseButton"));
        app.StepFrame(1.0f / 60.0f);
        Require(service->IsGameplayInputBlocked(), "PauseMenu re-opened");
        Require(service->HandleKeyPressed(static_cast<u32>(EKey::kESCAPE), app.GetWindowPtr()), "Esc cancels PauseMenu");
        Require(!service->IsGameplayInputBlocked(), "Esc closed PauseMenu cleanly");

        // M4.D: Performance measurement at 1920x1080 (Static kOnDemand vs Dynamic every-frame updates).
        Trace(trace_path, "before perf measurement");
        Render::Camera::sCurrent->OutputSize(1920u, 1080u);
        Render::Camera::sCurrent->Aspect(16.0f / 9.0f);
        Render::Camera::sCurrent->RecalculateMatrix(true);
        app.StepFrame(1.0f / 60.0f);

        const fs::path perf_csv = perf_dir / "gameui_m4_perf.csv";
        const PerfSummary static_perf = MeasureHudPerformance(app, *service, hud_handle, false, 60u, 180u,
                                                              perf_csv, "static_ondemand", false);
        const PerfSummary dynamic_perf = MeasureHudPerformance(app, *service, hud_handle, true, 60u, 180u,
                                                               perf_csv, "dynamic_everyframe", true);
        {
            std::ofstream perf_json(perf_dir / "gameui_m4_perf.json", std::ios::binary | std::ios::trunc);
            perf_json << std::fixed << std::setprecision(4)
                      << "{\n"
                      << "  \"configuration\": \"Debug\",\n"
                      << "  \"graphics_mode\": \"kHiddenCompat\",\n"
                      << "  \"resolution\": \"1920x1080\",\n"
                      << "  \"warmup_frames\": 60,\n"
                      << "  \"sample_frames\": 180,\n"
                      << "  \"static_ondemand\": {\n"
                      << "    \"mean_frame_ms\": " << static_perf._mean_frame_ms << ",\n"
                      << "    \"p95_frame_ms\": " << static_perf._p95_frame_ms << ",\n"
                      << "    \"mean_paint_build_ms\": " << static_perf._mean_paint_build_ms << ",\n"
                      << "    \"mean_gpu_upload_ms\": " << static_perf._mean_gpu_upload_ms << ",\n"
                      << "    \"mean_submit_ms\": " << static_perf._mean_submit_ms << ",\n"
                      << "    \"mean_draw_calls\": " << static_perf._mean_draw_calls << ",\n"
                      << "    \"mean_draw_nodes\": " << static_perf._mean_draw_nodes << ",\n"
                      << "    \"mean_uploaded_bytes\": " << static_perf._mean_uploaded_bytes << ",\n"
                      << "    \"mean_update_executed\": " << static_perf._mean_update_executed << ",\n"
                      << "    \"mean_update_skipped\": " << static_perf._mean_update_skipped << ",\n"
                      << "    \"resident_rt_bytes\": " << static_perf._resident_rt_bytes << "\n"
                      << "  },\n"
                      << "  \"dynamic_everyframe\": {\n"
                      << "    \"mean_frame_ms\": " << dynamic_perf._mean_frame_ms << ",\n"
                      << "    \"p95_frame_ms\": " << dynamic_perf._p95_frame_ms << ",\n"
                      << "    \"mean_paint_build_ms\": " << dynamic_perf._mean_paint_build_ms << ",\n"
                      << "    \"mean_gpu_upload_ms\": " << dynamic_perf._mean_gpu_upload_ms << ",\n"
                      << "    \"mean_submit_ms\": " << dynamic_perf._mean_submit_ms << ",\n"
                      << "    \"mean_draw_calls\": " << dynamic_perf._mean_draw_calls << ",\n"
                      << "    \"mean_draw_nodes\": " << dynamic_perf._mean_draw_nodes << ",\n"
                      << "    \"mean_uploaded_bytes\": " << dynamic_perf._mean_uploaded_bytes << ",\n"
                      << "    \"mean_update_executed\": " << dynamic_perf._mean_update_executed << ",\n"
                      << "    \"mean_update_skipped\": " << dynamic_perf._mean_update_skipped << ",\n"
                      << "    \"resident_rt_bytes\": " << dynamic_perf._resident_rt_bytes << "\n"
                      << "  }\n"
                      << "}\n";
        }

        Render::Camera stress_camera(16.0f / 9.0f, 0.1f, 100.0f);
        stress_camera.OutputSize(1280u, 720u);
        stress_camera.RecalculateMatrix(true);

        // M4.C: Nested Popup close order + focus restoration while GameUI element holds focus.
        Trace(trace_path, "before popup focus check");
        auto empty_scene = MakeRef<SceneManagement::Scene>("M4C_Empty");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(empty_scene);
        Render::Camera::sCurrent = Render::Camera::sMain = Render::Camera::sScene = &stress_camera;
        service->Tick();
        Require(service->WidgetCount() == 0u, "empty scene clears scene HUD");

        const UI::GameUIHandle popup_host = service->CreateWidget(kHudAssetPath, UI::EGameUIOwnership::kScene,
                                                                  UI::EGameUILayer::kScreen);
        Require(popup_host.IsValid(), "popup host widget created");
        UI::Widget *host_widget = service->GetWidget(popup_host);
        host_widget->SetSize({1280.0f, 720.0f});
        host_widget->Update(0.0f);
        Require(service->FocusElementByName(popup_host, "PauseButton"), "focus PauseButton before opening popups");
        UI::UIElement *expected_restore = UI::UIManager::Get()->GetFocusedElement();
        Require(expected_restore != nullptr && expected_restore->Name() == "PauseButton", "PauseButton holds focus");

        auto make_popup_content = [](const char *label)
        {
            auto box = MakeRef<UI::Border>();
            box->GetSlot()->Size({180.0f, 80.0f});
            box->AddChild<UI::Text>(label);
            return box;
        };
        UI::UIManager::Get()->ShowPopupAt(100.0f, 100.0f, make_popup_content("Popup1"), nullptr, app.GetWindowPtr());
        UI::UIManager::Get()->ShowPopupAt(140.0f, 140.0f, make_popup_content("Popup2"), nullptr, app.GetWindowPtr());
        Require(UI::UIManager::Get()->PopupCount() == 2u, "two nested popups opened");
        UI::UIManager::Get()->HidePopup();
        UI::UIManager::Get()->HidePopup();
        Require(UI::UIManager::Get()->PopupCount() == 0u, "nested popups closed cleanly");
        Require(UI::UIManager::Get()->GetFocusedElement() == expected_restore,
                "focus restores cleanly after nested popup close");
        Require(service->DestroyWidget(popup_host), "popup host widget released");

        // M4.C: Stress Loop 1 (500 create/bind/show/destroy cycles).
        Trace(trace_path, "before stress loop 1");
        const size_t baseline_subs = script->ActiveSubscriptionCount();
        for (u32 i = 0u; i < 500u; ++i)
        {
            const UI::GameUIHandle menu = service->CreateWidget(kPauseMenuPath, UI::EGameUIOwnership::kScene,
                                                                UI::EGameUILayer::kScreen);
            Require(menu.IsValid(), "stress loop 1 creates PauseMenu");
            service->SetInputMode(menu, UI::EGameUIInputMode::kBlocking);
            const UI::GameUIElementHandle resume = service->FindElementHandleByName(menu, "ResumeButton", nullptr);
            auto click_view = service->GetButtonClickView(resume);
            const auto sub = click_view.Subscribe([]() {});
            auto cancel_view = service->GetWidgetCancelView(menu);
            const auto cancel_sub = cancel_view.Subscribe([]() {});
            service->ShowWidget(menu, true);
            service->ShowWidget(menu, false);
            click_view.Unsubscribe(sub);
            cancel_view.Unsubscribe(cancel_sub);
            Require(service->DestroyWidget(menu), "stress loop 1 destroys PauseMenu");
        }
        auto diag = service->GetDiagnostics();
        Require(diag._active_widget_count == 0u && diag._click_channel_count == 0u &&
                    diag._click_subscriber_count == 0u && diag._cancel_channel_count == 0u &&
                    diag._cancel_subscriber_count == 0u && diag._registered_game_widget_count == 0u &&
                    !diag._blocking_context_pushed && diag._total_slot_count <= 4u,
                "stress loop 1 leaves zero leaked slots, channels, or subscribers");

        // M4.C: Stress Loop 2 (500 blocking open/close cycles).
        const UI::GameUIHandle persistent_menu = service->CreateWidget(kPauseMenuPath, UI::EGameUIOwnership::kPersistent,
                                                                       UI::EGameUILayer::kScreen);
        service->SetInputMode(persistent_menu, UI::EGameUIInputMode::kBlocking);
        service->ShowWidget(persistent_menu, false);
        for (u32 i = 0u; i < 500u; ++i)
        {
            Require(service->ShowWidget(persistent_menu, true), "stress loop 2 opens blocking menu");
            Require(service->IsGameplayInputBlocked(), "stress loop 2 pushes blocking context");
            Require(service->ShowWidget(persistent_menu, false), "stress loop 2 closes blocking menu");
            Require(!service->IsGameplayInputBlocked(), "stress loop 2 pops blocking context");
        }
        Require(service->DestroyWidget(persistent_menu), "stress loop 2 releases persistent menu");

        // M4.C: Stress Loop 3 (500 scene enter/exit cycles with HUD + Lua controller).
        Trace(trace_path, "before stress loop 3");
        const u64 resident_before_scene_stress = UI::UIRenderer::Get()->GetFrameStats()._ui_texture_cache_resident_bytes;
        for (u32 i = 0u; i < 500u; ++i)
        {
            auto hud_scene = MakeRef<SceneManagement::Scene>("M4C_StressScene", false);
            hud_scene->SetGameUIAssetGuid(Guid(kHudAssetGuidText));
            SceneManagement::SceneMgr::Get().OpenTemporaryScene(hud_scene);
            Application::Get()._is_playing_mode = true;
            Render::Camera::sCurrent = Render::Camera::sMain = Render::Camera::sScene = &stress_camera;
            service->Tick();
            Require(service->WidgetCount() == 1u, "stress loop 3 creates scene HUD");

            const ECS::Entity ctrl = hud_scene->AddObject("Controller", Guid::Generate());
            auto &sc = hud_scene->GetRegister().AddComponent<ECS::ScriptComponent>(ctrl, Guid(kHudScriptGuidText));
            script->UpdateComponent(hud_scene.get(), ctrl, sc, 1.0f / 60.0f);

            auto leave_scene = MakeRef<SceneManagement::Scene>("M4C_StressLeave", false);
            SceneManagement::SceneMgr::Get().OpenTemporaryScene(leave_scene);
            Application::Get()._is_playing_mode = true;
            Render::Camera::sCurrent = Render::Camera::sMain = Render::Camera::sScene = &stress_camera;
            service->Tick();
            SceneManagement::SceneMgr::Get().ReleaseRetiredRuntimeScene();
        }
        diag = service->GetDiagnostics();
        Require(diag._active_widget_count == 0u && diag._click_channel_count == 0u &&
                    diag._click_subscriber_count == 0u && diag._cancel_subscriber_count == 0u &&
                    !diag._blocking_context_pushed,
                "stress loop 3 leaves zero widgets, channels, or blocking state");
        Require(script->ActiveSubscriptionCount() == baseline_subs,
                "stress loop 3 leaves zero leaked script subscriptions");
        Require(UI::UIRenderer::Get()->GetFrameStats()._ui_texture_cache_resident_bytes == resident_before_scene_stress,
                "stress loop 3 does not grow resident UI texture cache bytes");

        // M4.C: Missing texture & missing scene HUD diagnostics + resize resilience.
        Trace(trace_path, "before missing texture & resize check");
        auto resize_scene = MakeRef<SceneManagement::Scene>("M4C_ResizeScene");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(resize_scene);
        Application::Get()._is_playing_mode = true;
        Render::Camera::sCurrent = Render::Camera::sMain = Render::Camera::sScene = &stress_camera;
        service->Tick();

        auto broken_asset = MakeRef<WidgetAsset>("BrokenHUD");
        broken_asset->SetDesignSize({640.0f, 360.0f});
        auto broken_root = MakeRef<UI::Canvas>();
        auto *broken_img = broken_root->AddChild<UI::Image>();
        broken_img->_texture_guid = "99999999-9999-4999-8999-999999999999";
        broken_img->PostDeserialize();
        auto *broken_bar = broken_root->AddChild<UI::ProgressBar>();
        UI::UIBrush missing_brush;
        missing_brush._type = UI::EUIBrushType::kTexture;
        missing_brush._texture_guid = "99999999-9999-4999-8999-999999999998";
        broken_bar->SetFillBrush(missing_brush);
        broken_asset->SetRoot(broken_root);
        const UI::GameUIHandle broken_handle = service->CreateWidget(broken_asset, UI::EGameUIOwnership::kScene);
        Require(broken_handle.IsValid(), "widget with missing textures still instantiates safely");
        for (const auto &[rw, rh] : std::array<std::pair<u32, u32>, 4>{{{1920u, 1080u}, {1280u, 720u}, {800u, 600u}, {3440u, 1440u}}})
        {
            const String step_msg = std::format("resize step {}x{}", rw, rh);
            Trace(trace_path, step_msg.c_str());
            Render::Camera::sCurrent->OutputSize(rw, rh);
            Render::Camera::sCurrent->Aspect(static_cast<f32>(rw) / static_cast<f32>(rh));
            app.StepFrame(1.0f / 60.0f);
            Require(pipeline->GetGameViewOutput() != nullptr &&
                        pipeline->GetGameViewOutput()->Width() == rw &&
                        pipeline->GetGameViewOutput()->Height() == rh,
                    "GameViewOutput tracks resize across resolutions");
        }
        Require(service->DestroyWidget(broken_handle), "broken widget destroyed cleanly");
        Trace(trace_path, "after resize check");

        auto missing_hud_scene = MakeRef<SceneManagement::Scene>("M4C_MissingSceneHUD", false);
        missing_hud_scene->SetGameUIAssetGuid(Guid("88888888-8888-4888-8888-888888888888"));
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(missing_hud_scene);
        Application::Get()._is_playing_mode = true;
        Render::Camera::sCurrent = Render::Camera::sMain = Render::Camera::sScene = &stress_camera;
        service->Tick();
        Render::Camera::sCurrent = Render::Camera::sMain = Render::Camera::sScene;
        service->Tick();
        Require(service->WidgetCount() == 0u, "missing scene HUD GUID fails cleanly with diagnostic");

        service->ReleaseAll();
        std::cout << "PASS: M4 cooked manifest_v1 runtime, 500x3 stress loops, popup focus, error diagnostics, and perf baseline\n"
                  << "PERF static_mean_ms=" << static_perf._mean_frame_ms << " static_p95_ms=" << static_perf._p95_frame_ms
                  << " dynamic_mean_ms=" << dynamic_perf._mean_frame_ms << " dynamic_p95_ms=" << dynamic_perf._p95_frame_ms << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "GameUIM4AcceptanceSmoke failed: " << error.what() << '\n';
        exit_code = 1;
    }

    Application::Get()._is_playing_mode = false;
    Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = nullptr;
    Render::RenderPipeline::Register(nullptr);
    app.Finalize();
    LogMgr::Shutdown();
    return exit_code;
}
