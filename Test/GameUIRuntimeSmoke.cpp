#include "Scene/EntitySerializer.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "AssetHandlerFixture.h"
// M1 acceptance smoke: WidgetAsset instances owned by GameUIService render into the dedicated
// game output surface, are isolated from each other, and are released with their scene.

#include "Assets/Documents/SpriteDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetHandlers.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/KeyCode.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "Framework/Script/ScriptSystem.h"
#include "Input/InputSystem.h"
#include "Framework/Script/ScriptSystemLua.h"
#include "Framework/Script/ScriptUI.h"
#include "Framework/Script/ScriptSpriteRenderer.h"
#include "Input/InputActionAsset.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/Camera.h"
#include "Render/2D/Sprite.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderPipeline.h"
#include "Render/Features/RenderFeature.h"
#include "Render/Renderer.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "UI/Basic.h"
#include "UI/Animation/UIAnimationSystem.h"
#include "UI/Container.h"
#include "UI/GameUI.h"
#include "UI/Style/UITheme.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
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
    constexpr const char *kPauseMenuGuidText = "2a8d6c4e-7b31-4f6a-9c02-6e5d4b3a1f04";
    constexpr const char *kPauseMenuPath = "project://Widgets/PauseMenu.alasset";
    constexpr const char *kHudScriptGuidText = "3b9e7d5f-8c42-4a7b-a1d3-7f6e5c4b2a05";
    constexpr const char *kHudScriptPath = "project://Scripts/HUDController.alasset";
    constexpr const char *kHudScriptSourcePath = "project://Scripts/HUDController.lua";
    // Project texture used by the fixture HUD; it proves serialized Image textures load at runtime.
    constexpr const char *kHudTextureGuidText = "7c2b6f1d-8f4e-4c71-9d2a-5b8e3c1a6f03";
    constexpr const char *kHudTextureAssetPath = "project://Textures/HUDBox.alasset";

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    void CheckExpiredDelegateEventView()
    {
        int stale_calls = 0;
        auto old_delegate = MakeScope<Delegate<>>();
        Delegate<>::EventView old_view = old_delegate->GetEventView();
        const Delegate<>::Handle old_handle = old_view.Subscribe([&stale_calls]() { ++stale_calls; });
        Require(old_handle != Delegate<>::kInvalidHandle, "live EventView accepts a subscription");
        old_delegate.reset();
        old_view.Unsubscribe(old_handle);
        Require(old_view.Subscribe([]() {}) == Delegate<>::kInvalidHandle, "expired EventView rejects new subscriptions");

        int new_calls = 0;
        auto new_delegate = MakeScope<Delegate<>>();
        Delegate<>::EventView new_view = new_delegate->GetEventView();
        const Delegate<>::Handle new_handle = new_view.Subscribe([&new_calls]() { ++new_calls; });
        old_view.Unsubscribe(new_handle);
        new_delegate->Invoke();
        Require(stale_calls == 0 && new_calls == 1, "stale EventView cannot unsubscribe a replacement channel");
    }

    class GameUISmokePipeline final : public Render::RenderPipeline
    {
    };

    class GameUISmokeApplication final : public Application
    {
    public:
        void RenderUI()
        {
            BeginFrame();
            PrepareRender();
            UpdateResources(1.0f / 60.0f);
            RenderFrame();
            RenderEditor();
            PresentFrame();
            EndFrame();
        }
    };

    struct HudAsset
    {
        Ref<WidgetAsset> _asset;
        Guid _image_guid;
        Guid _text_guid;
        Guid _ammo_text_guid;
        Guid _progress_guid;
        Guid _button_guid;
        Guid _hurt_button_guid;
        Guid _heal_button_guid;
        Guid _fire_button_guid;
    };

    UI::Button *AddHudButton(UI::Canvas *root, const String &name, const String &label, Vector2f position, Vector2f size)
    {
        auto *button = root->AddChild<UI::Button>(label);
        button->Name(name);
        button->GetSlotAs<UI::CanvasSlot>().Position(position).Size(size);
        return button;
    }

    HudAsset MakeHudAsset()
    {
        HudAsset hud;
        hud._asset = MakeRef<WidgetAsset>("MainHUD");
        hud._asset->SetDesignSize({320.0f, 180.0f});

        auto root = MakeRef<UI::Canvas>();
        root->Name("RootCanvas");
        auto *panel = root->AddChild<UI::Border>();
        panel->Name("Panel");
        panel->GetSlotAs<UI::CanvasSlot>().Position({8.0f, 8.0f}).Size({280.0f, 160.0f});
        panel->_bg_color = Color(0.05f, 0.06f, 0.08f, 0.92f);
        panel->_border_color = Color(0.15f, 0.16f, 0.20f, 1.0f);
        panel->Thickness(1.0f);
        // Background chrome must not swallow clicks intended for the HUD controls. The flag is
        // serialized so the behavior survives the asset round trip into the Player.
        panel->SetHitTestVisible(false);

        auto *progress = root->AddChild<UI::ProgressBar>();
        progress->Name("HealthBar");
        progress->GetSlotAs<UI::CanvasSlot>().Position({16.0f, 16.0f}).Size({180.0f, 24.0f});
        progress->_background._type = UI::EUIBrushType::kColor;
        progress->_background._tint = Color(0.10f, 0.11f, 0.13f, 1.0f);
        progress->_fill._type = UI::EUIBrushType::kColor;
        progress->_fill._tint = Color(0.82f, 0.18f, 0.18f, 1.0f);
        progress->_corner_radius = Vector4f(3.0f, 3.0f, 3.0f, 3.0f);

        auto *image = root->AddChild<UI::Image>();
        image->Name("SkillIcon");
        image->GetSlotAs<UI::CanvasSlot>().Position({206.0f, 16.0f}).Size({24.0f, 24.0f});
        image->_tint_color = Colors::kRed;
        image->_texture_guid = kHudTextureGuidText;

        auto *text = root->AddChild<UI::Text>("100 / 100");
        text->Name("HealthText");
        text->FontSize(18.0f);
        text->GetSlotAs<UI::CanvasSlot>().Position({16.0f, 48.0f}).Size({180.0f, 28.0f});
        auto *ammo = root->AddChild<UI::Text>("100 / 100");
        ammo->Name("AmmoText");
        ammo->FontSize(16.0f);
        ammo->GetSlotAs<UI::CanvasSlot>().Position({16.0f, 76.0f}).Size({180.0f, 26.0f});
        // Gameplay probe controls: each one drives the same Text/ProgressBar elements the script
        // updates, so Player acceptance can observe real damage/heal/ammo changes.
        UI::Button *pause = AddHudButton(root.get(), "PauseButton", "Pause", {16.0f, 108.0f}, {80.0f, 32.0f});
        UI::Button *hurt = AddHudButton(root.get(), "HurtButton", "Hurt", {104.0f, 108.0f}, {56.0f, 32.0f});
        UI::Button *heal = AddHudButton(root.get(), "HealButton", "Heal", {168.0f, 108.0f}, {56.0f, 32.0f});
        UI::Button *fire = AddHudButton(root.get(), "FireButton", "Fire", {232.0f, 108.0f}, {56.0f, 32.0f});

        hud._image_guid = image->GuidValue();
        hud._text_guid = text->GuidValue();
        hud._ammo_text_guid = ammo->GuidValue();
        hud._progress_guid = progress->GuidValue();
        hud._button_guid = pause->GuidValue();
        hud._hurt_button_guid = hurt->GuidValue();
        hud._heal_button_guid = heal->GuidValue();
        hud._fire_button_guid = fire->GuidValue();
        hud._asset->SetRoot(root);
        return hud;
    }

    UI::Text *FindText(UI::Widget *widget, const Guid &guid)
    {
        if (widget == nullptr || widget->Root() == nullptr)
            return nullptr;
        return widget->Root()->FindChildByGuid(guid)->As<UI::Text>();
    }

    void BindSmokeTexture(UI::Widget *widget, const HudAsset &hud, Render::Texture *texture)
    {
        UI::UIElement *element = widget->Root()->FindChildByGuid(hud._image_guid);
        Require(element != nullptr, "cloned HUD keeps element identity");
        auto *image = element->As<UI::Image>();
        Require(image != nullptr, "cloned HUD image type preserved");
        image->SetTexture(texture);
        image->_tint_color = Colors::kRed;
    }

    void CheckRuntimeControl(UI::GameUIService &service, const HudAsset &hud)
    {
        const UI::GameUIHandle a = service.CreateWidget(hud._asset, UI::EGameUIOwnership::kPersistent,
                                                        UI::EGameUILayer::kHud);
        const UI::GameUIHandle b = service.CreateWidget(hud._asset, UI::EGameUIOwnership::kPersistent,
                                                        UI::EGameUILayer::kScreen);
        Require(a.IsValid() && b.IsValid(), "control test instances created");

        Require(service.SetProgress(a, hud._progress_guid, 0.25f), "SetProgress accepts a ProgressBar");
        f32 value = 0.0f;
        Require(service.GetProgress(a, hud._progress_guid, value) && NearbyEqual(value, 0.25f),
                "GetProgress returns the instance value");
        Require(service.GetProgress(b, hud._progress_guid, value) && NearbyEqual(value, 1.0f),
                "instances do not share ProgressBar state");
        Require(service.SetProgress(a, hud._progress_guid, 2.0f), "SetProgress clamps upper bound");
        Require(service.GetProgress(a, hud._progress_guid, value) && NearbyEqual(value, 1.0f), "value clamps to 1");
        Require(service.SetProgress(a, hud._progress_guid, -1.0f), "SetProgress clamps lower bound");
        Require(service.GetProgress(a, hud._progress_guid, value) && NearbyEqual(value, 0.0f), "value clamps to 0");
        Require(service.SetProgress(a, hud._progress_guid, std::numeric_limits<f32>::quiet_NaN()),
                "SetProgress accepts non-finite input");
        Require(service.GetProgress(a, hud._progress_guid, value) && NearbyEqual(value, 0.0f),
                "non-finite progress normalizes to zero");

        Require(service.SetText(a, hud._text_guid, "25 / 100"), "SetText updates a Text element");
        String text;
        Require(service.GetText(a, hud._text_guid, text) && text == "25 / 100", "GetText returns the instance text");
        Require(service.GetText(b, hud._text_guid, text) && text == "100 / 100",
                "instances do not share Text state");
        Require(service.SetText(a, hud._ammo_text_guid, "7 / 120"), "SetText updates the ammo Text");
        Require(service.GetText(b, hud._ammo_text_guid, text) && text == "100 / 100",
                "ammo Text isolation is preserved");

        Require(service.SetElementVisible(a, hud._image_guid, false), "SetElementVisible hides an element");
        Require(!service.IsElementVisible(a, hud._image_guid), "hidden element state is observable");
        Require(service.IsElementVisible(b, hud._image_guid), "other instance image stays visible");
        Require(service.SetElementVisible(a, hud._image_guid, true), "SetElementVisible shows an element");

        Require(!service.SetProgress(a, hud._text_guid, 0.5f), "type mismatch reports failure");
        Require(!service.SetText(a, hud._progress_guid, "bad"), "SetText rejects a non-text element");
        Require(!service.SetImageTexture(a, hud._image_guid, "project://Textures/DoesNotExist.alasset"),
                "missing texture reference reports failure");
        Require(!service.SetText(a, Guid::Generate(), "bad"), "unknown element GUID reports failure");

        UI::Widget *widget = service.GetWidget(a);
        Require(widget != nullptr, "control instance resolves");
        const u64 invalidation = widget->GetInvalidationCount();
        Require(service.SetProgress(a, hud._progress_guid, 0.4f), "progress change");
        Require(widget->GetInvalidationCount() == invalidation + 1u,
                "progress value change invalidates paint exactly once");
        Require(service.SetProgress(a, hud._progress_guid, 0.4f), "idempotent progress change");
        Require(widget->GetInvalidationCount() == invalidation + 1u,
                "unchanged progress value does not rebuild paint");

        Require(service.DestroyWidget(a), "control instance A released");
        Require(!service.SetProgress(a, hud._progress_guid, 0.5f), "stale handle rejects ProgressBar writes");
        Require(!service.GetText(a, hud._text_guid, text), "stale handle rejects Text reads");
        Require(!service.SetElementVisible(a, hud._image_guid, true), "stale handle rejects visibility writes");
        Require(service.DestroyWidget(b), "control instance B released");
        Require(service.WidgetCount() == 0u, "control test leaves no instances");
    }

    void CheckLuaDataApi()
    {
        auto *script = ScriptSystem::TryGet();
        Require(script != nullptr, "ScriptSystem is owned by the runtime");
        if (!script->IsEnabled())
        {
            std::cout << "Lua scripting disabled; Lua data API checks skipped\n";
            return;
        }
        const String code = R"(
            lua_ui_hud = ui.create_widget("project://Widgets/MainHUD.alasset")
            lua_ui_hud_valid = lua_ui_hud:is_valid()
            lua_ui_health = lua_ui_hud:find_text("HealthText")
            lua_ui_health:set_text("33 / 100")
            lua_ui_health_text = lua_ui_health:get_text()
            lua_ui_health_text_ok = lua_ui_health_text == "33 / 100"
            lua_ui_bar = lua_ui_hud:find_progress_bar("HealthBar")
            lua_ui_bar:set_value(0.33)
            lua_ui_bar_value = lua_ui_bar:get_value()
            lua_ui_missing = lua_ui_hud:find_text("DoesNotExist")
            lua_ui_missing_valid = lua_ui_missing:is_valid()
            lua_ui_health:set_visible(false)
            lua_ui_health_hidden = not lua_ui_health:is_visible()
            lua_ui_health:set_visible(true)
            lua_ui_stale = lua_ui_health
            lua_ui_hud:destroy()
            lua_ui_stale_valid = lua_ui_stale:is_valid()
            lua_ui_stale_text = lua_ui_stale:get_text()
            lua_ui_stale_text_ok = lua_ui_stale_text == ""
            lua_ui_stale_value = lua_ui_stale:is_visible()
        )";
        Require(script->RunString(code, "gameui_lua_data_api"), "Lua UI data API chunk executes");
        Require(script->GetGlobalBool("lua_ui_hud_valid"), "Lua creates a widget handle");
        Require(script->GetGlobalBool("lua_ui_missing_valid") == false, "Lua missing element is invalid");
        Require(script->GetGlobalBool("lua_ui_health_text_ok"), "Lua text update round-trips");
        Require(std::abs(script->GetGlobalNumber("lua_ui_bar_value") - 0.33) < 1e-4, "Lua progress round-trips");
        Require(script->GetGlobalBool("lua_ui_health_hidden"), "Lua element visibility toggles");
        Require(script->GetGlobalBool("lua_ui_stale_valid") == false, "Lua stale widget handle is invalid");
        Require(script->GetGlobalBool("lua_ui_stale_text_ok"), "Lua stale text read returns empty");
        Require(script->GetGlobalBool("lua_ui_stale_value") == false, "Lua stale visibility read is false");
    }

    void ClickElement(UI::Widget *widget, UI::UIElement *element)
    {
        Require(widget != nullptr && element != nullptr, "click target resolves");
        // Each helper call models an independent click. The widget merges rapid repeated clicks on
        // the same target into kMouseDoubleClick, so separate the synthetic clicks like a user would.
        std::this_thread::sleep_for(std::chrono::milliseconds(420));
        const Vector4f rect = element->GetArrangeRect();
        const Vector2f point{rect.x + rect.z * 0.5f, rect.y + rect.w * 0.5f};
        UI::UIEvent down{};
        down._type = UI::UIEvent::EType::kMouseDown;
        down._mouse_position = point;
        down._key_code = EKey::kLBUTTON;
        widget->OnEvent(down);
        UI::UIEvent up = down;
        up._type = UI::UIEvent::EType::kMouseUp;
        widget->OnEvent(up);
        Require(UI::UIManager::Get()->_capture_target == nullptr, "mouse capture is released after a click");
    }

    void ClickElementByName(UI::GameUIService &service, UI::GameUIHandle hud, const char *name)
    {
        UI::Widget *widget = service.GetWidget(hud);
        String error;
        const UI::GameUIElementHandle handle = service.FindElementHandleByName(hud, name, &error);
        Require(handle.IsValid(), "click target element resolves by name");
        ClickElement(widget, service.FindElement(hud, handle._element));
    }

    void CheckInputRouting(UI::GameUIService &service, const HudAsset &hud)
    {
        // Load from disk: this proves asset-authored hit-test flags survive the round trip, which is
        // exactly what the packaged Player relies on.
        const UI::GameUIHandle handle = service.CreateWidget(kHudAssetPath, UI::EGameUIOwnership::kPersistent);
        Require(handle.IsValid(), "input test instance loads from the saved asset");
        UI::Widget *widget = service.GetWidget(handle);
        Require(widget != nullptr, "input test widget resolves");
        widget->SetSize({320.0f, 180.0f});
        widget->SetPosition(Vector2f::kZero);
        widget->Update(0.0f);

        String error;
        UI::UIElement *panel_element = service.FindElementByName(handle, "Panel", &error);
        Require(panel_element != nullptr, "serialized panel resolves");
        auto *panel = panel_element->As<UI::Border>();
        Require(panel != nullptr && !panel->IsHitTestVisible(), "serialized panel stays click-through");
        UI::UIElement *bar_element = service.FindElementByName(handle, "HealthBar", &error);
        Require(bar_element != nullptr, "serialized progress bar resolves");
        auto *bar = bar_element->As<UI::ProgressBar>();
        Require(bar != nullptr, "serialized progress bar keeps its type");
        Require(!bar->IsHitTestVisible(), "progress bar is not a hit target");
        UI::UIElement *pause_element = service.FindElementByName(handle, "PauseButton", &error);
        Require(pause_element != nullptr, "serialized pause button resolves");
        auto *pause = pause_element->As<UI::Button>();
        Require(pause != nullptr && pause->IsHitTestVisible(), "serialized buttons stay interactive");

        // Clicking empty panel space must not steal the event from the game widget's controls.
        u64 button_clicks = 0u;
        const UI::GameUIElementHandle pause_handle = service.FindElementHandleByName(handle, "PauseButton", &error);
        Delegate<>::EventView click_view = service.GetButtonClickView(pause_handle);
        const Delegate<>::Handle subscription = click_view.Subscribe([&button_clicks]() { ++button_clicks; });
        Require(subscription != Delegate<>::kInvalidHandle, "button click channel subscribes");
        const Vector4f panel_rect = panel->GetArrangeRect();
        UI::UIEvent background{};
        background._type = UI::UIEvent::EType::kMouseDown;
        background._mouse_position = {panel_rect.x + panel_rect.z - 20.0f, panel_rect.y + 40.0f};
        background._key_code = EKey::kLBUTTON;
        widget->OnEvent(background);
        UI::UIEvent background_up = background;
        background_up._type = UI::UIEvent::EType::kMouseUp;
        widget->OnEvent(background_up);
        Require(button_clicks == 0u, "background click does not trigger HUD buttons");
        Require(UI::UIManager::Get()->_capture_target == nullptr, "background click does not capture the mouse");

        ClickElement(widget, pause);
        Require(button_clicks == 1u, "button click reaches the GameUI channel");
        click_view.Unsubscribe(subscription);
        click_view.Unsubscribe(subscription);
        ClickElement(widget, pause);
        Require(button_clicks == 1u, "unsubscribed button channel stays quiet and double-unsubscribe is safe");
        Require(service.DestroyWidget(handle), "input test instance released");
    }

    struct ScriptProbeAsset
    {
        Guid _guid;
        String _asset_path;
        Path _source_path;
    };

    ScriptProbeAsset RegisterProbeScript(const fs::path &project_dir, const char *file_name)
    {
        ScriptProbeAsset probe;
        probe._guid = Guid::Generate();
        probe._asset_path.clear();
        probe._source_path = project_dir / "Assets/Scripts" / file_name;
        auto script = MakeRef<ScriptAsset>(PathUtils::ToUtf8(probe._source_path));
        AssetCommitEntry candidate;
        candidate._guid = probe._guid;
        candidate._object = std::move(script);
        Require(Ailu::AssetSystemTestAccess::Registry(AssetSystem::Get()).CommitGroup(probe._guid, {std::move(candidate)}, {},
                                                                       EAssetUpdateReason::kInitialLoad)._success,
                "isolated script fixture publishes one Registry snapshot without introducing a runtime resource pool");
        return probe;
    }

    void WriteProbeScript(const ScriptProbeAsset &probe, const char *source)
    {
        std::filesystem::create_directories(probe._source_path.parent_path());
        std::ofstream(probe._source_path) << source;
        Require(std::filesystem::exists(probe._source_path), "probe script source is written");
    }

    const char *kProbeScriptV1 = R"LUA(
local Probe = {}

function Probe:on_create()
    self.health = 75
    self.clicks = 0
    self.bound = false
    reg_probe_v1_clicks = 0
end

function Probe:refresh()
    if not self.hud or not self.hud:is_valid() then return end
    self.health_text:set_text(string.format("%d / 100", self.health))
    self.health_bar:set_value(self.health / 100)
end

function Probe:bind()
    if self.bound then return true end
    local hud = ui.get_scene_hud()
    if not hud:is_valid() then return false end
    self.hud = hud
    self.health_text = hud:find_text("HealthText")
    self.health_bar = hud:find_progress_bar("HealthBar")
    self.hurt = hud:find_button("HurtButton")
    if not self.health_text:is_valid() or not self.health_bar:is_valid() or not self.hurt:is_valid() then
        return false
    end
    self.hurt:on_click(function()
        self.health = self.health - 15
        self.clicks = self.clicks + 1
        reg_probe_v1_clicks = self.clicks
        reg_probe_v1_health = self.health
        self:refresh()
    end)
    self.bound = true
    self:refresh()
    return true
end

function Probe:on_update(dt)
    self:bind()
end

return Probe
)LUA";

    const char *kProbeScriptV2 = R"LUA(
local Probe = {}

function Probe:on_create()
    self.health = 50
    self.clicks = 0
    self.bound = false
    reg_probe_v2_clicks = 0
end

function Probe:refresh()
    if not self.hud or not self.hud:is_valid() then return end
    self.health_text:set_text(string.format("%d / 100", self.health))
    self.health_bar:set_value(self.health / 100)
end

function Probe:bind()
    if self.bound then return true end
    local hud = ui.get_scene_hud()
    if not hud:is_valid() then return false end
    self.hud = hud
    self.health_text = hud:find_text("HealthText")
    self.health_bar = hud:find_progress_bar("HealthBar")
    self.hurt = hud:find_button("HurtButton")
    if not self.health_text:is_valid() or not self.health_bar:is_valid() or not self.hurt:is_valid() then
        return false
    end
    reg_probe_v2_subscription = self.hurt:on_click(function()
        reg_probe_v2_clicks = (reg_probe_v2_clicks or 0) + 1
        self.health = self.health - 15
        self.clicks = self.clicks + 1
        reg_probe_v2_health = self.health
        self:refresh()
    end)
    self.bound = true
    self:refresh()
    return true
end

function Probe:on_update(dt)
    self:bind()
end

function Probe:on_reload()
    reg_probe_reloaded = 2
    -- ScriptSystem invokes on_reload instead of on_create on prototype rebuild, so the instance
    -- must initialize its gameplay state here.
    self.health = 50
    self.clicks = 0
    self.bound = false
    reg_probe_v2_clicks = 0
    self:bind()
    reg_probe_stale_text = self.health_text
end
return Probe
)LUA";

    void CheckScriptClickAndReload(UI::GameUIService &service, const HudAsset &hud, Render::Camera *camera,
                                   const fs::path &project_dir)
    {
        auto *script = ScriptSystem::TryGet();
        Require(script != nullptr && script->IsEnabled(), "script system supports the script reload check");

        auto script_scene = MakeRef<SceneManagement::Scene>("GameUI_ScriptProbe");
        script_scene->SetGameUIAssetGuid(Guid(kHudAssetGuidText));
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(script_scene);
        Render::Camera::sCurrent = camera;
        Application::Get()._is_playing_mode = true;
        service.Tick();
        Require(service.WidgetCount() == 1u, "script probe scene instantiates the HUD");
        const UI::GameUIHandle hud_handle = service.GetSceneHudHandle();
        Require(hud_handle.IsValid(), "script probe resolves the scene HUD handle");
        UI::Widget *hud_widget = service.GetWidget(hud_handle);
        Require(hud_widget != nullptr, "script probe HUD widget resolves");
        hud_widget->SetSize({320.0f, 180.0f});
        hud_widget->Update(0.0f);

        const ScriptProbeAsset probe = RegisterProbeScript(project_dir, "HUDClickProbe.lua");
        WriteProbeScript(probe, kProbeScriptV1);
        const ECS::Entity entity = script_scene->AddObject("HUDClickProbe");
        auto &component = script_scene->GetRegister().AddComponent<ECS::ScriptComponent>(entity, probe._guid);

        script->UpdateComponent(script_scene.get(), entity, component, 1.0f / 60.0f);
        Require(script->GetGlobalInt("reg_probe_v1_clicks", -1) == 0, "script instance starts with no clicks");

        ClickElementByName(service, hud_handle, "HurtButton");
        Require(script->GetGlobalInt("reg_probe_v1_clicks", -1) == 1, "Lua click subscription receives the event");
        Require(script->GetGlobalInt("reg_probe_v1_health", -1) == 60, "Lua gameplay state advanced");
        String text;
        Require(service.GetText(hud_handle, hud._text_guid, text) && text == "60 / 100",
                "Lua click drives the HUD text");
        f32 value = 0.0f;
        Require(service.GetProgress(hud_handle, hud._progress_guid, value) && NearbyEqual(value, 0.60f),
                "Lua click drives the HUD progress bar");

        // Hot reload: the old Lua closure must be released before the new prototype is bound.
        WriteProbeScript(probe, kProbeScriptV2);
        script->OnScriptFileChanged(probe._source_path);
        script->Tick(1.0f / 60.0f);
        // The frame loop syncs component enabled state after the reload queue, before game callbacks.
        script->UpdateComponent(script_scene.get(), entity, component, 1.0f / 60.0f);
        Require(script->GetGlobalInt("reg_probe_reloaded", 0) == 2, "script reload rebuilt the instance");
        Require(script->GetGlobalInt("reg_probe_v2_subscription", 0) > 0, "reloaded script subscribes a click callback");
        Require(service.GetText(hud_handle, hud._text_guid, text) && text == "50 / 100",
                "reloaded script resets its own HUD state");

        // The native probe proves the service channel survives the reload; the Lua counters show
        // that the old closure was released and the new one owns the click.
        const UI::GameUIElementHandle hurt_handle = service.FindElementHandleByName(hud_handle, "HurtButton", nullptr);
        auto click_view = service.GetButtonClickView(hurt_handle);
        u64 native_clicks = 0u;
        const Delegate<>::Handle native_subscription = click_view.Subscribe([&native_clicks]() { ++native_clicks; });
        Require(native_subscription != Delegate<>::kInvalidHandle, "service channel accepts a native probe");

        ClickElementByName(service, hud_handle, "HurtButton");
        Require(native_clicks == 1u, "service click channel still fires after script reload");
        Require(script->GetGlobalInt("reg_probe_v1_clicks", -1) == 1, "old click callback no longer fires");
        Require(script->GetGlobalInt("reg_probe_v2_clicks", -1) == 1, "new click callback receives the event");
        click_view.Unsubscribe(native_subscription);
        Require(service.GetText(hud_handle, hud._text_guid, text) && text == "35 / 100",
                "reloaded script owns HUD updates");
        Require(service.GetProgress(hud_handle, hud._progress_guid, value) && NearbyEqual(value, 0.35f),
                "reloaded script updates the progress bar");

        // Scene unload destroys the HUD and clears the script instance's subscriptions.
        auto empty_scene = MakeRef<SceneManagement::Scene>("GameUI_ScriptProbeEmpty");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(empty_scene);
        Render::Camera::sCurrent = camera;
        service.Tick();
        Require(service.WidgetCount() == 0u, "scene unload releases the script probe HUD");
        Require(!service.GetButtonClickView(hurt_handle).Subscribe([]() {}),
                "released widget no longer exposes a click channel");
        Require(script->GetGlobalInt("reg_probe_v2_clicks", -1) == 1, "unload leaves no extra click callbacks");

        // A handle captured by Lua before unload must fail safely instead of touching freed UI.
        Require(script->RunString("reg_probe_stale_valid = reg_probe_stale_text:is_valid(); "
                                  "reg_probe_stale_text:set_text('stale')",
                                  "gameui_stale_handle_probe"),
                "stale Lua UI handle operations do not raise");
        Require(script->GetGlobalBool("reg_probe_stale_valid") == false, "stale Lua UI handle reports invalid");
    }

    void CheckScriptWidgetOwnership(UI::GameUIService &service, Render::Camera *camera, const fs::path &project_dir)
    {
        auto *script = ScriptSystem::TryGet();
        auto scene = MakeRef<SceneManagement::Scene>("ScriptWidgetOwnership");
        scene->SetGameUIAssetGuid(Guid(kHudAssetGuidText));
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
        Render::Camera::sCurrent = camera;
        Application::Get()._is_playing_mode = true;
        const auto probe = RegisterProbeScript(project_dir, "WidgetOwnership.lua");
        const String source = "local probe = {}\nfunction probe:on_create()\n"
                              "  reg_owned_scene_hud = ui.get_scene_hud()\n"
                              "  reg_owned_first = ui.create_widget('" + String(kHudAssetPath) + "')\n"
                              "  reg_owned_second = ui.create_widget('" + String(kHudAssetPath) + "')\n"
                              "end\nreturn probe\n";
        WriteProbeScript(probe, source.c_str());
        const auto entity = scene->AddObject("WidgetOwner");
        auto &component = scene->GetRegister().AddComponent<ECS::ScriptComponent>(entity, probe._guid);
        script->UpdateComponent(scene.get(), entity, component, 1.0f / 60.0f);
        Require(service.WidgetCount() == 3u && script->RunString(
                    "reg_owned_initial = reg_owned_scene_hud:is_valid() and reg_owned_first:is_valid() and reg_owned_second:is_valid(); "
                    "reg_owned_old_first = reg_owned_first; reg_owned_old_second = reg_owned_second", "widget_owner_first_frame") &&
                    script->GetGlobalBool("reg_owned_initial"), "on_create discovers scene HUD before Tick and retains two dynamic instances");
        WriteProbeScript(probe, (source + "-- reload ownership\n").c_str());
        script->OnScriptFileChanged(probe._source_path);
        script->Tick(0.0f);
        Require(service.WidgetCount() == 3u && script->RunString(
                    "reg_owned_reloaded = not reg_owned_old_first:is_valid() and not reg_owned_old_second:is_valid() "
                    "and reg_owned_first:is_valid() and reg_owned_second:is_valid() and reg_owned_scene_hud:is_valid()", "widget_owner_reload") &&
                    script->GetGlobalBool("reg_owned_reloaded"), "script reload destroys only its old dynamic widgets before rebuilding");
        script->DestroyComponent(scene.get(), entity, component);
        Require(service.WidgetCount() == 1u && service.GetSceneHudHandle().IsValid(), "component destroy releases dynamic widgets while borrowed scene HUD survives");
        Require(script->RunString("reg_owned_stale = not reg_owned_first:is_valid() and not reg_owned_second:is_valid()", "widget_owner_destroy") &&
                    script->GetGlobalBool("reg_owned_stale"), "destroyed dynamic Lua handles fail safely");
        auto empty = MakeRef<SceneManagement::Scene>("ScriptWidgetOwnershipDone");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(empty);
        Render::Camera::sCurrent = camera;
        service.Tick();
        Require(service.WidgetCount() == 0u, "ownership probe leaves no widgets");
    }

    void CheckScriptBorrowedResources(UI::GameUIService &service, Render::Camera *camera, const fs::path &project_dir)
    {
#if AILU_ENABLE_LUA_SCRIPTING
        auto *scripts = ScriptSystem::TryGet();
        Require(scripts != nullptr && scripts->IsEnabled(), "borrowed resource regression requires the real Lua ScriptSystem");
        auto host = MakeRef<WidgetAsset>("BorrowedResourcesHost");
        host->SetDesignSize({320.0f, 180.0f});
        auto *rows = host->Root()->AddChild<UI::VerticalBox>();
        rows->Name("Items");
        rows->GetSlotAs<UI::CanvasSlot>().Position({8.0f, 8.0f}).Size({300.0f, 96.0f});
        auto *animated = host->Root()->AddChild<UI::Text>("Borrowed");
        animated->Name("Animated");
        animated->GetSlotAs<UI::CanvasSlot>().Position({8.0f, 120.0f}).Size({240.0f, 32.0f});
        auto *unowned = host->Root()->AddChild<UI::Text>("Unowned tween");
        unowned->Name("Unowned");
        unowned->GetSlotAs<UI::CanvasSlot>().Position({8.0f, 156.0f}).Size({240.0f, 24.0f});
        auto row = MakeRef<WidgetAsset>("BorrowedResourcesRow");
        row->SetDesignSize({300.0f, 32.0f});
        auto row_button = MakeRef<UI::Button>("Row");
        row_button->Name("RowAction");
        row->SetRoot(row_button);
        const auto host_asset = AssetSystem::Get().Authoring().CreateAndSave("project://Widgets/BorrowedResourcesHost.alasset", host);
        const auto row_asset = AssetSystem::Get().Authoring().CreateAndSave("project://Widgets/BorrowedResourcesRow.alasset", row);
        Require(host_asset._success && row_asset._success, "borrowed-resource host and row use actual Widget asset publication");
        auto scene = MakeRef<SceneManagement::Scene>("ScriptBorrowedResources", false);
        scene->SetGameUIAssetGuid(host_asset._guid);
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
        Render::Camera::sCurrent = camera;
        Application::Get()._is_playing_mode = true;
        service.Tick();
        const auto hud = service.GetSceneHudHandle();
        Require(hud.IsValid() && service.WidgetCount() == 1u, "borrowed-resource probe begins with exactly its actual Scene HUD");
        const auto probe = RegisterProbeScript(project_dir, "BorrowedResources.lua");
        const auto source = [](u32 version)
        {
            return "local version = " + std::to_string(version) + R"LUA(
local Probe = {}
function Probe:on_create()
    reg_borrowed_hud = ui.get_scene_hud()
    reg_borrowed_list = reg_borrowed_hud:create_list('Items', Widget('project://Widgets/BorrowedResourcesRow.alasset'))
    assert(reg_borrowed_list:is_valid() and reg_borrowed_list:set_keys({'a', 'b'}))
    reg_borrowed_tween = reg_borrowed_hud:find_element('Animated'):fade_to(0.2, 30.0, 'linear')
    assert(reg_borrowed_tween:is_playing())
    assert(reg_bind_delegate(function()
        local key = 'reg_borrowed_delegate_v' .. version
        _G[key] = (_G[key] or 0) + 1
    end) ~= 0)
    assert(reg_bind_router(function()
        local key = 'reg_borrowed_router_v' .. version
        _G[key] = (_G[key] or 0) + 1
    end) ~= 0)
    reg_borrowed_version = version
end
function Probe:on_reload()
    self:on_create()
end
return Probe
)LUA";
        };
        WriteProbeScript(probe, source(1u).c_str());
        const auto entity = scene->AddObject("BorrowedResourcesOwner");
        auto &component = scene->GetRegister().AddComponent<ECS::ScriptComponent>(entity, probe._guid);
        const size_t subscription_baseline = scripts->ActiveSubscriptionCount();
        Delegate<> delegate;
        EventRouter<u32> router;
        bool delegate_reload = true, router_reload = true;
        const auto reload = [&](u32 version)
        {
            WriteProbeScript(probe, source(version).c_str());
            scripts->OnScriptFileChanged(probe._source_path);
            scripts->Tick(0.0f);
            scripts->UpdateComponent(scene.get(), entity, component, 0.0f);
        };
        delegate.GetEventView().Subscribe([&]()
        {
            if (delegate_reload)
            {
                delegate_reload = false;
                reload(2u);
            }
        });
        router.GetEventView().Subscribe(17u, [&]()
        {
            if (router_reload)
            {
                router_reload = false;
                reload(3u);
            }
        });
        const auto unrelated_tween = UI::UIManager::Get()->Animations().To(service.FindElement(hud, unowned->GuidValue()),
            UI::EUIAnimProperty::kOpacityMultiplier, 0.7f, 30.0f, UI::EUIEase::kLinear);
        Require(UI::UIManager::Get()->Animations().IsPlaying(unrelated_tween),
                "native unrelated target owns a live 30-second tween outside script ownership");
        // Declared after both native channels, so exceptional cleanup cannot retain callbacks into a destroyed EventRouter.
        struct ProbeCleanup
        {
            ScriptSystem *_scripts;
            Ref<SceneManagement::Scene> _scene;
            ECS::Entity _entity;
            UI::UIAnimationHandle _unrelated_tween;
            bool _armed = true, _component_destroyed = false;
            void Clear()
            {
                if (!_armed)
                {
                    return;
                }
                _armed = false;
                if (!_component_destroyed && _scene->IsValidEntity(_entity))
                {
                    if (auto *component = _scene->GetRegister().GetComponent<ECS::ScriptComponent>(_entity); component != nullptr)
                    {
                        _scripts->DestroyComponent(_scene.get(), _entity, *component);
                    }
                }
                _scripts->GetState()["reg_bind_delegate"] = sol::nil;
                _scripts->GetState()["reg_bind_router"] = sol::nil;
            }
            ~ProbeCleanup()
            {
                Clear();
                if (auto *manager = UI::UIManager::Get(); manager != nullptr)
                {
                    manager->Animations().Cancel(_unrelated_tween);
                }
            }
        } cleanup{scripts, scene, entity, unrelated_tween};
        scripts->GetState()["reg_bind_delegate"] = [scripts, view = delegate.GetEventView()](sol::protected_function callback) mutable
        {
            return scripts->BindLuaDelegate(view, std::move(callback));
        };
        scripts->GetState()["reg_bind_router"] = [scripts, view = router.GetEventView()](sol::protected_function callback) mutable
        {
            return scripts->BindLuaEventRouter(view, 17u, std::move(callback));
        };
        struct BorrowedValues
        {
            ScriptUIList _list;
            ScriptUIAnimation _tween;
        };
        const auto read_current = [&]()
        {
            return BorrowedValues{scripts->GetState()["reg_borrowed_list"].get<ScriptUIList>(),
                scripts->GetState()["reg_borrowed_tween"].get<ScriptUIAnimation>()};
        };
        const auto current_is_owned = [&](const BorrowedValues &value)
        {
            auto *container = service.FindElement(hud, rows->GuidValue());
            return service.GetSceneHudHandle() == hud && service.WidgetCount() == 1u && service.IsListValid(value._list._handle) &&
                UI::UIManager::Get()->Animations().IsPlaying(value._tween._animation) &&
                UI::UIManager::Get()->Animations().IsPlaying(unrelated_tween) && container != nullptr &&
                container->GetChildren().size() == 2u && scripts->ActiveSubscriptionCount() == subscription_baseline + 2u;
        };
        scripts->UpdateComponent(scene.get(), entity, component, 0.0f);
        auto first = read_current();
        Require(scripts->GetGlobalInt("reg_borrowed_version", 0) == 1 && current_is_owned(first),
                "Lua on_create owns two rows and a real tween inside the borrowed HUD, plus exactly two subscriptions");
        delegate.Invoke();
        const auto second = read_current();
        Require(scripts->GetGlobalInt("reg_borrowed_version", 0) == 2 && !service.IsListValid(first._list._handle) &&
                    !UI::UIManager::Get()->Animations().IsPlaying(first._tween._animation) && current_is_owned(second),
                "reload during native delegate dispatch retires old list/tween while retaining the borrowed HUD and fresh owned resources");
        Require(scripts->GetGlobalInt("reg_borrowed_delegate_v1", 0) == 0 && scripts->GetGlobalInt("reg_borrowed_delegate_v2", 0) == 0,
                "copied old Lua delegate listener is rejected by its retired owner epoch and fresh listener waits for the next event");
        delegate.Invoke();
        Require(scripts->GetGlobalInt("reg_borrowed_delegate_v1", 0) == 0 && scripts->GetGlobalInt("reg_borrowed_delegate_v2", 0) == 1,
                "next independent delegate event invokes only the current script version");
        router.Invoke(17u);
        const auto third = read_current();
        Require(scripts->GetGlobalInt("reg_borrowed_version", 0) == 3 && !service.IsListValid(second._list._handle) &&
                    !UI::UIManager::Get()->Animations().IsPlaying(second._tween._animation) && current_is_owned(third),
                "reload during native router dispatch independently retires the second epoch and keeps exactly fresh owned resources");
        Require(scripts->GetGlobalInt("reg_borrowed_router_v2", 0) == 0 && scripts->GetGlobalInt("reg_borrowed_router_v3", 0) == 0,
                "copied old keyed Lua router listener is rejected by its retired owner epoch");
        router.Invoke(17u);
        delegate.Invoke();
        Require(scripts->GetGlobalInt("reg_borrowed_router_v3", 0) == 1 && scripts->GetGlobalInt("reg_borrowed_delegate_v3", 0) == 1 &&
                    scripts->GetGlobalInt("reg_borrowed_delegate_v2", 0) == 1,
                "later independent router/delegate dispatch reaches only the final script epoch");
        const auto focus_item = service.FindListItem(third._list._handle, "a");
        const auto focus_button = service.FindItemElementByName(focus_item, "RowAction");
        auto *focus_element = service.FindElement(hud, focus_button._element);
        Require(focus_element != nullptr && service.FocusElement(hud, focus_button._element),
                "borrowed-list owner cleanup regression establishes actual native item focus");
        bool destroyed_in_diff = false, pending_owner_revoked = false;
        const auto focus_token = focus_element->_on_focus_lost.Subscribe([&]()
        {
            scripts->DestroyComponent(scene.get(), entity, component);
            cleanup._component_destroyed = true;
            destroyed_in_diff = true;
            pending_owner_revoked = !service.IsListValid(third._list._handle) &&
                scripts->ActiveSubscriptionCount() == subscription_baseline;
        });
        String diff_error;
        Require(!service.SetListKeys(third._list._handle, {"replacement"}, &diff_error) && diff_error == "owner_lost" &&
                    destroyed_in_diff && pending_owner_revoked,
                "actual focus-lost callback destroys the ScriptComponent during diff and its owner cleanup accepts deferred list retirement");
        focus_element->_on_focus_lost.Unsubscribe(focus_token);
        cleanup.Clear();
        auto *container = service.FindElement(hud, rows->GuidValue());
        Require(container != nullptr && container->GetChildren().empty() && service.GetSceneHudHandle() == hud && service.WidgetCount() == 1u &&
                    !service.IsListValid(third._list._handle) && !UI::UIManager::Get()->Animations().IsPlaying(third._tween._animation) &&
                    scripts->ActiveSubscriptionCount() == subscription_baseline && UI::UIManager::Get()->Animations().IsPlaying(unrelated_tween),
                "in-diff component destruction clears owned rows/tween/subscriptions while borrowed HUD and unrelated native tween survive");
        std::ofstream(project_dir.parent_path() / "m3-borrowed-resource-report.json")
            << "{\"passed\":true,\"versions\":[1,2,3],\"delegate_v1\":" << scripts->GetGlobalInt("reg_borrowed_delegate_v1", 0)
            << ",\"delegate_v2\":" << scripts->GetGlobalInt("reg_borrowed_delegate_v2", 0)
            << ",\"delegate_v3\":" << scripts->GetGlobalInt("reg_borrowed_delegate_v3", 0)
            << ",\"router_v2\":" << scripts->GetGlobalInt("reg_borrowed_router_v2", 0)
            << ",\"router_v3\":" << scripts->GetGlobalInt("reg_borrowed_router_v3", 0)
            << ",\"subscriptions_baseline\":" << subscription_baseline << ",\"subscriptions_restored\":" << scripts->ActiveSubscriptionCount()
            << ",\"borrowed_hud_count\":" << service.WidgetCount() << ",\"rows_after_destroy\":" << container->GetChildren().size()
            << ",\"destroyed_in_diff\":" << (destroyed_in_diff ? "true" : "false") << ",\"unrelated_tween_preserved\":"
            << (UI::UIManager::Get()->Animations().IsPlaying(unrelated_tween) ? "true" : "false") << "}\n";
        Require(UI::UIManager::Get()->Animations().Cancel(unrelated_tween), "fixture explicitly cancels only its unrelated native tween after verification");
        auto empty = MakeRef<SceneManagement::Scene>("ScriptBorrowedResourcesDone", false);
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(empty);
        Render::Camera::sCurrent = camera;
        service.Tick();
#else
        (void) service;
        (void) camera;
        (void) project_dir;
        Require(false, "borrowed-resource Lua regressions require scripting enabled");
#endif
    }

    void CheckTypedAssetRuntime(UI::GameUIService &service, Render::Camera *camera, const fs::path &project_dir)
    {
        auto *script = ScriptSystem::TryGet();
        Require(script != nullptr && script->IsEnabled(), "typed resource check has a real ScriptSystem");
        auto &input_system = Application::Get().GetInputSystem();
        auto controls = MakeRef<InputActionAsset>("M4TypedControls");
        InputActionMap map("M4TypedMap");
        InputAction action("M4TypedSubmit");
        action.SetId(0x4d340001u);
        map.AddAction(std::move(action));
        controls->AddActionMap(std::move(map));
        const auto created = AssetSystem::Get().Authoring().CreateAndSave("project://Input/M4TypedControls.alasset", controls);
        Require(created._success && !created._guid.IsEmpty(), "typed runtime Input asset uses common creation/save/registration");

        auto scene = MakeRef<SceneManagement::Scene>("GameUI_TypedAssets");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
        Render::Camera::sCurrent = camera;
        Application::Get()._is_playing_mode = true;
        service.Tick();
        Require(service.WidgetCount() == 0u, "typed runtime check starts with an empty scene-owned UI set");
        const ScriptProbeAsset probe = RegisterProbeScript(project_dir, "TypedAssetsProbe.lua");
        const String source = "local probe = {}\n-- @property\nprobe.page = Widget('" + String(kHudAssetPath) +
                              "')\n-- @property\nprobe.actions = InputAction('" + created._guid.ToString() + R"LUA(')
function probe:on_create()
    self.created_widget = ui.create_widget(self.page)
    reg_typed_widget_valid = self.created_widget:is_valid()
    reg_typed_input_loaded = input:load_action_asset(self.actions)
    reg_typed_action_available = input:has_action("M4TypedSubmit")
    reg_typed_widget_stale = self.created_widget
end
function probe:on_destroy()
    self.created_widget:destroy()
    reg_typed_destroyed = true
end
return probe
)LUA";
        WriteProbeScript(probe, source.c_str());
        const ECS::Entity entity = scene->AddObject("TypedAssetsProbe");
        auto &component = scene->GetRegister().AddComponent<ECS::ScriptComponent>(entity, probe._guid);
        Require(script->SynchronizeComponentProperties(component), "typed property defaults synchronize without executing Lua");
        Require(component._properties.size() == 2u && !component._properties[0]._is_override && !component._properties[1]._is_override,
                "real ScriptComponent holds two source-owned typed defaults");
        script->UpdateComponent(scene.get(), entity, component, 1.0f / 60.0f);
        Require(script->GetGlobalBool("reg_typed_widget_valid") && service.WidgetCount() == 1u,
                "component self.page opaque reference creates a real native GameUI instance");
        Require(script->GetGlobalBool("reg_typed_input_loaded") && script->GetGlobalBool("reg_typed_action_available") &&
                    input_system.FindAction("M4TypedSubmit") != nullptr,
                "component self.actions opaque reference loads the real InputSystem action map");
        script->DestroyComponent(scene.get(), entity, component);
        Require(script->GetGlobalBool("reg_typed_destroyed") && service.WidgetCount() == 0u,
                "component destruction releases its created native widget");
        Require(script->RunString("reg_typed_widget_stale_valid = reg_typed_widget_stale:is_valid()", "typed_asset_stale_handle") &&
                    !script->GetGlobalBool("reg_typed_widget_stale_valid"), "released typed-created widget leaves a safely invalid Lua handle");
        Require(input_system.RemoveRuntimeActionMap("M4TypedMap") && input_system.FindAction("M4TypedSubmit") == nullptr,
                "typed Input runtime map and action lookup are unregistered after the check");
        input_system.RemoveAllContexts();
        input_system.LoadAsset(InputActionAsset("TypedProbeCleanup"));
        auto empty_scene = MakeRef<SceneManagement::Scene>("GameUI_TypedAssetsEmpty");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(empty_scene);
        Render::Camera::sCurrent = camera;
        service.Tick();
        Require(service.WidgetCount() == 0u, "typed runtime check leaves no scene-owned widgets");
        std::cout << "PASS: typed ScriptComponent Widget/Input references instantiate and clean up in the native Application\n";
    }

    void CheckAssetCloneIsolation(const HudAsset &hud)
    {
        auto first = hud._asset->CreateInstance();
        auto second = hud._asset->CreateInstance();
        Require(first != nullptr && second != nullptr && first.get() != second.get(), "two instances are distinct");
        UI::Text *first_text = FindText(first.get(), hud._text_guid);
        UI::Text *second_text = FindText(second.get(), hud._text_guid);
        Require(first_text != nullptr && second_text != nullptr, "instance text elements exist");
        Require(first_text->GetText() == "100 / 100" && second_text->GetText() == "100 / 100",
                "instances start from the authored text");
        first_text->SetText("42 / 100");
        Require(second_text->GetText() == "100 / 100", "mutating one instance must not affect another");
        UI::Text *asset_text = hud._asset->Root()->FindChildByGuid(hud._text_guid)->As<UI::Text>();
        Require(asset_text != nullptr && asset_text->GetText() == "100 / 100",
                "mutating an instance must not affect the source asset");
        auto *button = first->Root()->FindChildByGuid(hud._button_guid)->As<UI::Button>();
        Require(button != nullptr && button->GetText() == "Pause", "button label survives asset instantiation");
        auto *progress = first->Root()->FindChildByGuid(hud._progress_guid)->As<UI::ProgressBar>();
        Require(progress != nullptr && NearbyEqual(progress->GetValue(), 1.0f),
                "progress bar survives asset instantiation");
    }

    void CheckHandleLifetime(UI::GameUIService &service, const HudAsset &hud)
    {
        const UI::GameUIHandle first = service.CreateWidget(hud._asset, UI::EGameUIOwnership::kScene);
        const UI::GameUIHandle second = service.CreateWidget(hud._asset, UI::EGameUIOwnership::kScene,
                                                             UI::EGameUILayer::kScreen);
        Require(first.IsValid() && second.IsValid() && !(first == second), "handles are unique");
        Require(service.WidgetCount() == 2u, "both instances are tracked");
        Require(service.GetWidget(first) != service.GetWidget(second), "instances own separate widgets");

        Require(service.ShowWidget(first, false), "hiding a game widget succeeds");
        Require(!service.IsWidgetVisible(first), "hidden state is observable");
        Require(service.ShowWidget(first, true), "showing a game widget succeeds");
        Require(service.IsWidgetVisible(first), "visible state is observable");
        Require(!service.ShowWidget(UI::GameUIHandle{}, false), "invalid handles are rejected");

        Require(service.DestroyWidget(second), "destroying an instance succeeds");
        Require(!service.DestroyWidget(second), "destroying twice is rejected without releasing another slot");
        Require(service.GetWidget(second) == nullptr, "destroyed handle no longer resolves");
        Require(service.GetWidget(first) != nullptr, "destroying one instance keeps the other");

        const UI::GameUIHandle reused = service.CreateWidget(hud._asset, UI::EGameUIOwnership::kScene);
        Require(reused.IsValid() && !(reused == second), "reused slots get a new generation");
        Require(service.GetWidget(reused) != nullptr, "new generation resolves");
        Require(service.WidgetCount() == 2u, "reused slot keeps the instance count");

        Require(service.DestroyWidget(first), "first instance released");
        Require(service.DestroyWidget(reused), "replacement instance released");
        Require(service.WidgetCount() == 0u, "handle lifetime checks leave no instances");
    }

    bool SaveWidgetAsset(const Ref<WidgetAsset> &widget_asset, const Guid &guid, const String &asset_path)
    {
        const Path system_path = AssetSystem::GetResSysPath(asset_path);
        std::filesystem::create_directories(std::filesystem::path(system_path).parent_path());
        AssetRecord record;
        record._guid = guid;
        record._uri = asset_path;
        record._type = WidgetAsset::StaticType();
        record._name = widget_asset->Name();
        AssetSaveContext save_context;
        save_context._record = &record;
        save_context._snapshot = widget_asset;
        save_context._system_path = system_path;
        save_context._storage = &AssetSystem::Get().Storage();
        save_context._database = &AssetSystem::Get().Database();
        save_context._registry = &AssetSystem::Get().GetAssetRegistry();
        WidgetAssetHandler widget_handler;
        IAssetHandler &handler = widget_handler;
        return Test::WriteFixtureDocument(system_path, handler.Save(save_context));
    }

    void CheckAuthoredStylePersistence()
    {
        // Color documents use an sRGB round trip, so compare linear channels with floating-point tolerance.
        const auto colors_match = [](const Color &a, const Color &b)
        {
            return NearbyEqual(a.r, b.r, 0.00001f) && NearbyEqual(a.g, b.g, 0.00001f) &&
                   NearbyEqual(a.b, b.b, 0.00001f) && NearbyEqual(a.a, b.a, 0.00001f);
        };
        auto asset = MakeRef<WidgetAsset>("InstanceStyleProbe");
        auto *canvas = asset->Root()->As<UI::Canvas>();
        auto *border = canvas->AddChild<UI::Border>();
        auto *text = border->AddChild<UI::Text>("Authored style");
        auto *button = canvas->AddChild<UI::Button>("Acquire");
        const Color authored_color(0.91f, 0.24f, 0.12f, 1.0f);
        UI::UIBrush background;
        background._type = UI::EUIBrushType::kColor;
        background._tint = Color(0.02f, 0.09f, 0.17f, 0.85f);
        UI::UIControlVisual button_face;
        button_face._background = background;
        button->GetStyleOverride().SetNormal(button_face);
        button_face._background._tint = Colors::kGreen;
        button->GetStyleOverride().SetFocused(button_face);
        canvas->GetStyleOverride().SetBackground(background);
        border->GetStyleOverride().SetBackground(background);
        border->GetStyleOverride().SetCornerRadius(9.0f);
        text->GetStyleOverride().SetContentColor(authored_color);
        text->GetStyleOverride().SetFontSize(27.0f);
        const auto text_guid = text->GuidValue();
        const auto border_guid = border->GuidValue();
        const String path = "project://Widgets/InstanceStyleProbe.alasset";
        Require(SaveWidgetAsset(asset, Guid::Generate(), path), "public local override setters save through Widget handler");
        auto reopened = AssetSystem::Get().LoadSnapshot<WidgetAsset>(path);
        Require(reopened != nullptr, "styled asset reopens through ResourceMgr");
        auto *manager = UI::UIManager::Get();
        auto *previous_theme = manager->GetTheme();
        UI::UITheme dark = UI::UITheme::DefaultDark();
        UI::UITheme light = UI::UITheme::DefaultLight();
        for (auto *theme : {&dark, &light})
        {
            manager->SetTheme(theme);
            auto first = reopened->CreateInstance();
            auto second = reopened->CreateInstance();
            auto *first_text = FindText(first.get(), text_guid);
            auto *second_text = FindText(second.get(), text_guid);
            auto *first_border = first->Root()->FindChildByGuid(border_guid)->As<UI::Border>();
            auto *first_button = first->Root()->FindChildByGuid(button->GuidValue())->As<UI::Button>();
            Require(first_button && colors_match(first_button->GetPresentedVisual()->_background._tint, background._tint) &&
                    colors_match(first_button->GetStyleOverride()._focused._background._tint, Colors::kGreen), "button normal and focus styles survive asset cloning");
            Require(first_text && second_text && first_border, "reopened clones preserve authored control identity");
            Require(colors_match(first_text->GetPresentedVisual()->_content_color, authored_color), "clone text color overrides both global themes");
            Require(NearbyEqual(first_text->FontSize(), 27.0f), "clone text size overrides both global themes");
            Require(colors_match(first_border->GetPresentedVisual()->_background._tint, background._tint) &&
                        first_border->GetPresentedVisual()->_corner_radius == Vector4f(9.0f), "clone border styling overrides global theme");
            Require(colors_match(first->Root()->GetPresentedVisual()->_background._tint, background._tint), "clone Canvas background survives reopen");
            first_text->GetStyleOverride().SetContentColor(Colors::kGreen);
            first_text->InvalidateStyle();
            Require(colors_match(first_text->GetPresentedVisual()->_content_color, Colors::kGreen) &&
                        colors_match(second_text->GetPresentedVisual()->_content_color, authored_color), "runtime instance style remains isolated");
        }
        manager->SetTheme(previous_theme);
    }

    void CheckColdScriptSprite(SceneManagement::Scene &scene)
    {
        const String uri = "project://Sprites/ScriptOnly.alasset";
        const Guid guid = Guid::Generate();
        SpriteAssetDocument document;
        document._header._guid = guid.ToString();
        document._header._asset_type = Render::Sprite::StaticType()->FullName();
        document._header._asset_name = "ScriptOnly";
        const fs::path path = AssetSystem::GetResSysPath(uri);
        fs::create_directories(path.parent_path());
        JsonArchive archive;
        for (const auto &property : document.GetType()->GetProperties())
            property.Serialize(&document, archive);
        Require(archive.Save(path.wstring()), "cold script sprite fixture saved");
        auto &resources = AssetSystem::Get();
        const auto metadata = resources.Authoring().RegisterDocument(uri, Render::Sprite::StaticType());
        Require(metadata._success && !resources.GetHandle<Render::Sprite>(guid).ResolveMutableSnapshot(), "script sprite starts as registered metadata only");
        const auto entity = scene.AddObject("ScriptSprite");
        auto &component = scene.GetRegister().AddComponent<ECS::SpriteRendererComponent>(entity);
        ScriptSpriteRenderer renderer{&scene, entity};
        renderer.SetSprite(ScriptAssetValue::FromReference("Sprite", uri));
        Require(component.SpriteSnapshot() && component._sprite_guid == guid && resources.GetHandle<Render::Sprite>(guid).Resolve(),
                "first script assignment loads and publishes a cold sprite for rendering");
        renderer.SetSprite(ScriptAssetValue::Sprite());
        Require(!component.SpriteSnapshot() && component._sprite_guid.IsEmpty(), "clearing script sprite removes the render reference");
    }

    Ref<WidgetAsset> MakePauseMenuAsset()
    {
        auto asset = MakeRef<WidgetAsset>("PauseMenu");
        asset->SetDesignSize({320.0f, 180.0f});
        auto root = MakeRef<UI::Canvas>();
        root->Name("RootCanvas");
        auto *panel = root->AddChild<UI::Border>();
        panel->Name("PausePanel");
        panel->GetSlotAs<UI::CanvasSlot>().Position({8.0f, 8.0f}).Size({280.0f, 130.0f});
        panel->_bg_color = Color(0.04f, 0.05f, 0.07f, 0.96f);
        panel->_border_color = Color(0.20f, 0.22f, 0.28f, 1.0f);
        panel->Thickness(2.0f);
        panel->SetHitTestVisible(false);
        auto *title = root->AddChild<UI::Text>("Paused");
        title->Name("PausedText");
        title->FontSize(22.0f);
        title->GetSlotAs<UI::CanvasSlot>().Position({16.0f, 16.0f}).Size({240.0f, 36.0f});
        auto *resume = root->AddChild<UI::Button>("Resume");
        resume->Name("ResumeButton");
        resume->GetSlotAs<UI::CanvasSlot>().Position({16.0f, 72.0f}).Size({120.0f, 32.0f});
        auto *exit_btn = root->AddChild<UI::Button>("Exit");
        exit_btn->Name("ExitButton");
        exit_btn->GetSlotAs<UI::CanvasSlot>().Position({148.0f, 72.0f}).Size({120.0f, 32.0f});
        asset->SetRoot(root);
        return asset;
    }

    UI::Widget *CheckSceneDeclaredHud(UI::GameUIService &service, const HudAsset &hud, Render::Camera *camera)
    {
        const Guid hud_guid(kHudAssetGuidText);
        const String asset_path = kHudAssetPath;
        Require(SaveWidgetAsset(hud._asset, hud_guid, asset_path), "WidgetAsset saves to the project asset path");
        Require(AssetSystem::Get().LoadSnapshot<WidgetAsset>(asset_path) != nullptr,
                "saved WidgetAsset reloads through the normal handler");

        auto scene_a = MakeRef<SceneManagement::Scene>("GameUI_DeclaredA");
        scene_a->SetGameUIAssetGuid(hud_guid);
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene_a);
        Render::Camera::sCurrent = camera;
        Application::Get()._is_playing_mode = true;
        const auto early_hud = service.GetSceneHudHandle();
        Require(early_hud.IsValid() && service.WidgetCount() == 1u, "scene-declared HUD is discoverable before the first UI Tick");
        service.Tick();
        Require(service.GetSceneHudHandle() == early_hud && service.WidgetCount() == 1u, "scene HUD lookup and Tick are idempotent");
        const auto extra = service.CreateWidget(asset_path);
        Require(extra.IsValid() && extra != early_hud && service.WidgetCount() == 2u, "intentional same-template instances remain independent");
        service.DestroyWidget(extra);
        UI::Widget *declared = nullptr;
        for (const auto &registered : UI::UIManager::Get()->_widgets)
        {
            if (registered->IsGameUI())
                declared = registered.get();
        }
        Require(declared != nullptr, "scene-declared HUD registers a game widget");

        auto scene_b = MakeRef<SceneManagement::Scene>("GameUI_DeclaredB");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene_b);
        Render::Camera::sCurrent = camera;
        service.Tick();
        Require(service.WidgetCount() == 0u, "switching to a scene without HUD releases the previous HUD");
        for (const auto &registered : UI::UIManager::Get()->_widgets)
            Require(registered.get() != declared, "scene-declared HUD is removed from UIManager");

        auto scene_c = MakeRef<SceneManagement::Scene>("GameUI_DeclaredC");
        scene_c->SetGameUIAssetGuid(hud_guid);
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene_c);
        Render::Camera::sCurrent = camera;
        service.Tick();
        Require(service.WidgetCount() == 1u, "returning to a HUD scene rebuilds the widget from the asset");
        if (service.WidgetCount() == 1u)
        {
            for (const auto &registered : UI::UIManager::Get()->_widgets)
            {
                if (registered->IsGameUI())
                    declared = registered.get();
            }
        }
        Require(declared != nullptr, "HUD scene rebuild leaves a game widget");
        auto *hud_image = declared->Root()->FindChildByGuid(hud._image_guid)->As<UI::Image>();
        Require(hud_image != nullptr, "scene-declared HUD keeps its serialized image element");
        // Texture import is an editor/cook pipeline step; the fixture keeps the GUID for those runs and
        // the smoke binds a runtime texture to verify drawing.
        return declared;
    }

    void CheckSceneOwnership(UI::GameUIService &service, const HudAsset &hud, Render::Camera *camera)
    {
        Application::Get()._is_playing_mode = true;
        service.Tick();

        auto scene_a = MakeRef<SceneManagement::Scene>("GameUI_A");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene_a);
        Render::Camera::sCurrent = camera;
        service.Tick();

        const UI::GameUIHandle scene_widget = service.CreateWidget(hud._asset, UI::EGameUIOwnership::kScene);
        const UI::GameUIHandle persistent_widget = service.CreateWidget(hud._asset, UI::EGameUIOwnership::kPersistent);
        Require(scene_widget.IsValid() && persistent_widget.IsValid(), "scene and persistent instances created");
        UI::Widget *scene_widget_ptr = service.GetWidget(scene_widget);

        auto scene_b = MakeRef<SceneManagement::Scene>("GameUI_B");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene_b);
        Render::Camera::sCurrent = camera;
        service.Tick();
        Require(service.GetWidget(scene_widget) == nullptr, "scene-owned widget is released when the scene changes");
        Require(service.GetWidget(persistent_widget) != nullptr, "persistent widget survives a scene change");
        for (const auto &registered : UI::UIManager::Get()->_widgets)
            Require(registered.get() != scene_widget_ptr, "released widget is removed from UIManager");

        Require(service.DestroyWidget(persistent_widget), "persistent widget can be released explicitly");
        Require(service.WidgetCount() == 0u, "scene switch leaves no tracked instances");
    }

    void CheckRenderedOutput(GameUISmokeApplication &app, UI::GameUIService &service, const HudAsset &hud,
                             UI::Widget *widget, Render::Texture *smoke_texture, const fs::path &capture_dir)
    {
        Require(widget != nullptr, "render instance resolves");
        auto *render_button = widget->Root()->FindChildByGuid(hud._button_guid)->As<UI::Button>();
        Require(render_button != nullptr && render_button->GetText() == "Pause",
                "rendered instance keeps the authored button label");
        BindSmokeTexture(widget, hud, smoke_texture);

        for (u32 frame = 0u; frame < 3u; ++frame)
            app.RenderUI();

        auto *pipeline = Render::RenderPipeline::Instance();
        Require(pipeline != nullptr, "render pipeline available");
        auto *game_output = pipeline->GetGameViewOutput();
        Require(game_output != nullptr, "game output surface exists");
        Require(service.ViewContext()._output == game_output, "service view binds the game output surface");
        Require(pipeline->GetGameViewTarget() == game_output, "GameView target is the HUD-composited surface");
        auto *widget_output = std::get<0>(widget->GetOutput());
        Require(widget_output == game_output, "game widget draws into the game output surface");
        auto *scene_target = pipeline->GetTarget(0);
        Require(scene_target != nullptr && scene_target != game_output, "game output is separate from camera color");
        Require(game_output->Width() == scene_target->Width() && game_output->Height() == scene_target->Height(),
                "game output matches the camera output size");
        Require(!UI::UIRenderer::Get()->GetPreparedWidgetBlocks(widget).empty(), "HUD geometry was prepared");

        Render::GraphicsContext::Get().WaitForGpu();
        auto cmd = Render::CommandBufferPool::Get("GameUISmokeCapture");
        Render::ImageCaptureTextureDesc source;
        source._debug_name = "GameViewOutput";
        source._has_explicit_restore_state = true;
        source._restore_state = Render::EResourceState::kRenderTarget;
        Render::ImageCaptureSequenceDesc sequence;
        sequence._output_directory = capture_dir.wstring();
        sequence._file_prefix = "gameui_hud";
        sequence._output_format = Render::EImageCaptureOutputFormat::kPng;
        sequence._tone_map_hdr = false;
        const auto session = Render::ImageCaptureService::CaptureOnce(*cmd, game_output, source, sequence);
        Render::GraphicsContext::Get().ExecuteCommandBufferSync(cmd);
        Render::CommandBufferPool::Release(cmd);
        Render::GraphicsContext::Get().WaitForGpu();
        for (u32 attempt = 0u;; ++attempt)
        {
            Render::ImageCaptureService::Tick();
            const auto status = Render::ImageCaptureService::GetStatus(session);
            Require(status._state != Render::EImageCaptureState::kFailed, "game output capture failed");
            if (status._state == Render::EImageCaptureState::kCompleted)
                break;
            Require(attempt < 1000u, "game output capture timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        app.RenderUI();
    }

    void WriteProjectTexture(const fs::path &project_dir)
    {
        const fs::path texture_dir = project_dir / "Assets/Textures";
        fs::create_directories(texture_dir);
        fs::create_directories(project_dir / "Library");
        const fs::path source = fs::path(Application::GetAiluRoot()) / "Engine/Res/Icons/file.png";
        fs::copy_file(source, texture_dir / "HUDBox.png", fs::copy_options::overwrite_existing);
        std::ofstream texture_document(texture_dir / "HUDBox.alasset");
        texture_document << R"({
                "_header":{"_format_version":1,"_guid":")" << kHudTextureGuidText
            << R"(","_asset_type":"Ailu::Render::Texture2D","_asset_name":"HUDBox","_dependencies":[]},
                "_file":"HUDBox.png",
                "_import_setting":{"_content":"kColor","_is_srgb":true,"_generate_mipmap":true,
                "_is_readable":false,"_max_size":"k2048x2048","_compression":"kAuto","_compression_quality":"kFast"}})";
        texture_document.flush();
        Require(texture_document.good(), "project HUD Texture document is written before runtime initialization");
        std::ofstream database(project_dir / "Library/AssetDatabase.json");
        database << R"({"assets":[{"guid":")" << kHudTextureGuidText << R"(","path":")"
            << kHudTextureAssetPath << R"(","type":"Ailu::Render::Texture2D"}]})";
        database.flush();
        Require(database.good(), "project HUD Texture metadata is written before runtime initialization");
    }

    void WriteHudControllerScript(const fs::path &project_dir)
    {
        const fs::path scripts_dir = project_dir / "Assets/Scripts";
        std::filesystem::create_directories(scripts_dir);
        std::ofstream(scripts_dir / "HUDController.lua") << R"LUA(
local HUDController = {}

local kMaxHealth = 100
local kMaxAmmo = 120
local kDamagePerHit = 15

function HUDController:on_create()
    self.bound = false
    self.pause_menu = nil
    self.health = 75
    self.ammo = 42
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
    -- The same HUD asset is driven by gameplay state; no element tree is rebuilt per update.
    self:refresh()
    self.pause_menu = ui.create_widget("project://Widgets/PauseMenu.alasset")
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
end

function HUDController:on_reload()
    self.bound = false
    self.pause_menu = nil
    self.health = 75
    self.ammo = 42
    self:bind_if_ready()
end

function HUDController:on_destroy()
    if self.pause_menu and self.pause_menu:is_valid() then
        self.pause_menu:destroy()
    end
end

return HUDController
)LUA";
        std::ofstream(scripts_dir / "HUDController.alasset")
            << R"({
                "_header":{"_format_version":1,"_guid":")" << kHudScriptGuidText
            << R"(","_asset_type":"Ailu::ScriptAsset","_asset_name":"HUDController","_dependencies":[]},
                "_file":"HUDController.lua"})";
    }

    void WriteEditorFixture(const HudAsset &hud, const fs::path &project_dir)
    {
        (void) hud;
        Require(SaveWidgetAsset(MakePauseMenuAsset(), Guid(kPauseMenuGuidText), kPauseMenuPath),
                "editor fixture pause menu saves");
        WriteHudControllerScript(project_dir);

        const String scene_path = kSceneAssetPath;
        const Path scene_system_path = AssetSystem::GetResSysPath(scene_path);
        std::filesystem::create_directories(std::filesystem::path(scene_system_path).parent_path());

        auto scene = MakeRef<SceneManagement::Scene>("MainHUDScene");
        const ECS::Entity environment_entity = scene->AddObject("Environment");
        auto &environment = scene->GetRegister().AddComponent<ECS::EnvironmentComponent>(environment_entity);
        environment._source = ECS::EEnvironmentSource::kProceduralSky;
        environment._procedural_sky._sky_color = Color(0.02f, 0.03f, 0.05f, 1.0f);
        environment._procedural_sky._ground_color = Color(0.01f, 0.01f, 0.012f, 1.0f);
        const ECS::Entity camera_entity = scene->AddObject("MainCamera");
        auto *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(camera_entity);
        tag->_tag = "MainCamera";
        auto &camera_component = scene->GetRegister().AddComponent<ECS::CCamera>(camera_entity);
        camera_component._camera.Type(Render::ECameraType::kPerspective);
        camera_component._camera.Position(Vector3f(0.0f, 1.0f, -5.0f));
        camera_component._camera.OutputSize(1600u, 900u);
        camera_component._camera.RecalculateMatrix(true);
        scene->SetGameUIAssetGuid(Guid(kHudAssetGuidText));
        const ECS::Entity controller_entity = scene->AddObject("HUDController");
        auto &script_component = scene->GetRegister().AddComponent<ECS::ScriptComponent>(controller_entity);
        script_component._script_asset = Guid(kHudScriptGuidText);

        AssetRecord record;
        record._guid = Guid(kSceneAssetGuidText);
        record._uri = scene_path;
        record._type = SceneAssetDocument::StaticType();
        record._name = scene->Name();
        AssetSaveContext save_context;
        save_context._record = &record;
        auto scene_document = MakeRef<SceneAssetDocument>();
        Require(SceneManagement::EntitySerializer::BuildSceneDocument(*scene, *scene_document), "capture explicit HUD fixture Scene");
        save_context._snapshot = scene_document;
        save_context._system_path = scene_system_path;
        save_context._storage = &AssetSystem::Get().Storage();
        save_context._database = &AssetSystem::Get().Database();
        save_context._registry = &AssetSystem::Get().GetAssetRegistry();
        SceneAssetHandler scene_handler;
        IAssetHandler &handler = scene_handler;
        Require(Test::WriteFixtureDocument(scene_system_path, handler.Save(save_context)), "editor fixture scene saves with its HUD reference and controller");

        std::filesystem::create_directories(project_dir / "Config");
        std::ofstream(project_dir / "Config/BuildProfiles.json")
            << R"({"version":1,"profiles":{"windows_development":{"platform":"windows_x64","configuration":"development","scenes":[")"
            << kSceneAssetPath << R"("],"additionalAssets":[")" << kPauseMenuGuidText
            << R"("],"dynamicReferencePolicy":"warn","packageFormat":"loose"}}})";
    }

    void CheckDiagnosticsAndSelfDestroy(UI::GameUIService &service, const HudAsset &hud)
    {
        const UI::GameUIHandle self_hud = service.CreateWidget(hud._asset, UI::EGameUIOwnership::kPersistent,
                                                               UI::EGameUILayer::kScreen);
        Require(self_hud.IsValid(), "self-destroy test widget created");
        UI::Widget *widget = service.GetWidget(self_hud);
        Require(widget != nullptr, "self-destroy test widget resolves");
        widget->SetSize({320.0f, 180.0f});
        widget->Update(0.0f);

        const UI::GameUIElementHandle btn_handle = service.FindElementHandleByName(self_hud, "PauseButton", nullptr);
        Require(btn_handle.IsValid(), "self-destroy pause button resolves");
        bool destroyed_in_callback = false;
        auto click_view = service.GetButtonClickView(btn_handle);
        const Delegate<>::Handle sub = click_view.Subscribe([&]()
        {
            destroyed_in_callback = service.DestroyWidget(self_hud);
        });
        Require(sub != Delegate<>::kInvalidHandle, "self-destroy callback subscribes");

        const UI::GameUIDiagnostics before = service.GetDiagnostics();
        Require(before._active_widget_count == 1u && before._click_channel_count >= 4u &&
                    before._click_subscriber_count == 1u && before._registered_game_widget_count == 1u,
                "diagnostics report active game widget and click channel counts");

        ClickElement(widget, service.FindElement(self_hud, btn_handle._element));
        Require(destroyed_in_callback, "callback can safely destroy its own widget");
        Require(!service.GetWidget(self_hud), "destroyed widget handle is immediately invalid");

        const UI::GameUIDiagnostics after = service.GetDiagnostics();
        Require(after._active_widget_count == 0u && after._click_channel_count == 0u &&
                    after._click_subscriber_count == 0u && after._registered_game_widget_count == 0u,
                "self-destroying callback leaves zero residual channels, widgets, or subscribers");
    }

    void CheckWidgetAssetReload(UI::GameUIService &service, const HudAsset &hud, Render::Camera *camera)
    {
        const Guid hud_guid(kHudAssetGuidText);
        auto hud_asset_entry = AssetSystem::Get().Database().Find(kHudAssetPath);
        if (!hud_asset_entry)
        {
            auto loaded = AssetSystem::Get().LoadSnapshot<WidgetAsset>(kHudAssetPath);
            Require(loaded != nullptr, "MainHUD loads into ResourceMgr for reload check");
            hud_asset_entry = AssetSystem::Get().Database().Find(kHudAssetPath);
        }
        Require(hud_asset_entry.has_value(), "MainHUD asset entry exists in ResourceMgr");

        auto reload_scene = MakeRef<SceneManagement::Scene>("GameUI_ReloadCheck");
        reload_scene->SetGameUIAssetGuid(hud_guid);
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(reload_scene);
        Render::Camera::sCurrent = camera;
        Application::Get()._is_playing_mode = true;
        service.Tick();

        const UI::GameUIHandle old_hud = service.GetSceneHudHandle();
        Require(old_hud.IsValid(), "reload test resolves initial scene HUD");
        const UI::GameUIElementHandle old_text = service.FindElementHandleByName(old_hud, "HealthText", nullptr);
        Require(old_text.IsValid(), "reload test resolves initial HealthText");

        const UI::GameUIHandle dynamic_hud = service.CreateWidget(kHudAssetPath, UI::EGameUIOwnership::kScene);
        Require(dynamic_hud.IsValid(), "reload test creates dynamic instance from path");

        // Save modified WidgetAsset and trigger ResourceMgr::ReloadAsset.
        HudAsset modified = MakeHudAsset();
        if (auto *text_el = modified._asset->Root()->FindChildByGuid(modified._text_guid)->As<UI::Text>())
            text_el->SetText("88 / 100");
        Require(SaveWidgetAsset(modified._asset, hud_guid, kHudAssetPath), "modified WidgetAsset saves for reload");
        Require(AssetSystem::Get().ReloadAsset(hud_asset_entry->_guid), "ResourceMgr reloads WidgetAsset");

        Require(service.GetWidget(old_hud) == nullptr, "old scene HUD handle is invalidated after WidgetAsset reload");
        Require(service.GetWidget(dynamic_hud) == nullptr, "old dynamic handle is invalidated after WidgetAsset reload");
        String text_value;
        Require(!service.GetText(old_text._widget, old_text._element, text_value),
                "old element handle fails after WidgetAsset reload");

        const UI::GameUIHandle new_hud = service.GetSceneHudHandle();
        Require(new_hud.IsValid() && !(new_hud == old_hud), "scene HUD is rebuilt with a new valid handle");
        const UI::GameUIElementHandle new_text = service.FindElementHandleByName(new_hud, "HealthText", nullptr);
        Require(new_text.IsValid() && service.GetText(new_text._widget, new_text._element, text_value) &&
                    text_value == "88 / 100",
                "rebuilt scene HUD reflects reloaded WidgetAsset data");

        // Restore original fixture asset before leaving.
        Require(SaveWidgetAsset(hud._asset, hud_guid, kHudAssetPath), "original WidgetAsset restored");
        Require(AssetSystem::Get().ReloadAsset(hud_asset_entry->_guid), "ResourceMgr reloads restored WidgetAsset");
        auto empty_scene = MakeRef<SceneManagement::Scene>("GameUI_ReloadCheckDone");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(empty_scene);
        Render::Camera::sCurrent = camera;
        service.Tick();
    }
}// namespace

int wmain(int argc, wchar_t **argv)
{
    if (argc > 3 || (argc == 3 && std::wstring(argv[2]) != L"--m3-script-only"))
    {
        return 2;
    }
    const bool m3_script_only = argc == 3;
    const fs::path artifact_root = argc >= 2
        ? fs::absolute(fs::path(argv[1])).lexically_normal()
        : fs::temp_directory_path() / ("AiluGameUISmoke_" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (m3_script_only && (fs::exists(artifact_root) ||
        (!artifact_root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/native-ui/") &&
         !artifact_root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-native-gameplay-20261204/integration-shared/") &&
         !artifact_root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01/") &&
         !artifact_root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m2/"))))
    {
        return 2;
    }
    const fs::path project_dir = artifact_root / "project";
    const fs::path capture_dir = artifact_root / "capture";
    fs::create_directories(project_dir);
    fs::create_directories(capture_dir);
    try
    {
        if (!m3_script_only)
        {
            CheckExpiredDelegateEventView();
        }
    }
    catch (const std::exception &error)
    {
        std::cerr << "GameUIRuntimeSmoke failed: " << error.what() << '\n';
        return 1;
    }
    WriteProjectTexture(project_dir);
    const fs::path project_path = project_dir / L"GameUISmoke.ailuproject";
    const fs::path config_path = artifact_root / L"EngineConfig.json";
    {
        std::ofstream(project_path) << R"({"_file_version":1,"_project_name":"GameUISmoke","_project_guid":"2d7f1a44-58d1-4bf1-9c25-7a52f67c31e9"})";
        std::ofstream(config_path) << R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,"isMultiThreadRender":false,"enable_graphics_job":false,"_enable_d3d12_debug_layer":true,"_enable_rdc":false,"_enable_pix":false})";
    }

    std::ofstream(artifact_root / "run.txt")
        << "project=" << project_path.string() << "\ncapture=" << capture_dir.string() << "\n";
    LogMgr::Init();
    Application::SetEngineConfigPath(config_path.wstring());
    GameUISmokeApplication app;
    ApplicationInitContext init;
    init._project_file_path = project_path.wstring();
    init._enable_audio = false;
    init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 320u;
    desc._window_height = desc._gameview_height = 180u;
    if (app.Initialize(desc, init) != 0)
    {
        LogMgr::Shutdown();
        return 3;
    }
    ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
    app.SetMultiThreadRendering(false);

    int result = 0;
    try
    {
        const auto texture_record = AssetSystem::Get().Database().Find(Guid(kHudTextureGuidText));
        Require(texture_record && texture_record->_type == Render::Texture2D::StaticType() && texture_record->_uri == kHudTextureAssetPath,
                "runtime Catalog contains the fixture's authored HUD Texture identity before Widget preparation");
        UI::UITheme theme = UI::UITheme::DefaultDark();
        UI::UIManager::Get()->SetTheme(&theme);

        Render::Camera camera(16.0f / 9.0f, 0.1f, 100.0f);
        camera.OutputSize(320u, 180u);
        Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = &camera;

        auto pipeline = MakeScope<GameUISmokePipeline>();
        Render::RenderPipeline::Register(pipeline.get());
        auto scene = MakeRef<SceneManagement::Scene>("GameUI_Smoke");
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
        Render::Camera::sCurrent = &camera;
        for (auto *feature : pipeline->GetRenderer()->GetFeatures())
            feature->SetActive(false);

        const HudAsset hud = MakeHudAsset();
        auto *service = UI::GameUIService::Get();
        Require(service != nullptr, "GameUIService is owned by the engine runtime");
        if (m3_script_only)
        {
            Require(SaveWidgetAsset(hud._asset, Guid(kHudAssetGuidText), kHudAssetPath) &&
                        AssetSystem::Get().Load<WidgetAsset>(kHudAssetPath) != nullptr,
                    "script-only setup publishes the existing HUD fixture without rerunning its asset/render acceptance");
            CheckScriptClickAndReload(*service, hud, &camera, project_dir);
            CheckScriptWidgetOwnership(*service, &camera, project_dir);
        }
        else
        {
            auto smoke_texture = Render::Texture2D::Create(4u, 4u, Render::ETextureFormat::kRGBA8UNorm);
            Vector<u8> pixels(4u * 4u * 4u, 255u);
            smoke_texture->SetPixelData(pixels.data(), 0u);
            smoke_texture->ApplySync();

            CheckAssetCloneIsolation(hud);
            CheckAuthoredStylePersistence();
            CheckColdScriptSprite(*scene);

            CheckHandleLifetime(*service, hud);
            CheckRuntimeControl(*service, hud);
            UI::Widget *declared_hud = CheckSceneDeclaredHud(*service, hud, &camera);
            CheckLuaDataApi();
            CheckInputRouting(*service, hud);
            CheckRenderedOutput(app, *service, hud, declared_hud, smoke_texture.get(), capture_dir);
            CheckScriptClickAndReload(*service, hud, &camera, project_dir);
            CheckSceneOwnership(*service, hud, &camera);
            CheckDiagnosticsAndSelfDestroy(*service, hud);
            CheckWidgetAssetReload(*service, hud, &camera);
            CheckScriptWidgetOwnership(*service, &camera, project_dir);
            WriteEditorFixture(hud, project_dir);
            CheckTypedAssetRuntime(*service, &camera, project_dir);
        }
        CheckScriptBorrowedResources(*service, &camera, project_dir);

        service->ReleaseAll();
        service->ReleaseAll();
        Require(!service->HasWidgets(), "release is idempotent");
        Require(!service->CreateWidget(hud._asset).IsValid(), "released service rejects new instances");
        UI::UIManager::Get()->SetTheme(nullptr);
        std::cout << (m3_script_only ? "PASS: M3 Lua owned resources and copied delegate/router reload guards\n" :
            "PASS: GameUI runtime ownership, isolation, scene scope and game output composite\n");
    }
    catch (const std::exception &error)
    {
        std::cerr << "GameUIRuntimeSmoke failed: " << error.what() << '\n';
        result = 1;
    }

    Application::Get()._is_playing_mode = false;
    Render::Camera::sCurrent = Render::Camera::sScene = Render::Camera::sMain = nullptr;
    Render::RenderPipeline::Register(nullptr);
    app.Finalize();
    LogMgr::Shutdown();

    if (m3_script_only)
    {
        std::ofstream(artifact_root / "m3-script-report.json")
            << "{\"passed\":" << (result == 0 ? "true" : "false") << ",\"mode\":\"m3-script-only\"}\n";
        return result;
    }
    // The editor fixture is written after shutdown so the runtime asset DB cannot overwrite it.
    {
        std::ofstream(project_path) << R"({"_file_version":1,"_project_name":"GameUISmoke","_project_guid":"2d7f1a44-58d1-4bf1-9c25-7a52f67c31e9","_startup_scene":")"
                                    << kSceneAssetPath << R"("})";
        std::filesystem::create_directories(project_dir / "Library");
        std::ofstream(project_dir / "Library/AssetDatabase.json")
            << R"({"assets":[
                {"guid":")" << kHudAssetGuidText << R"(","path":")" << kHudAssetPath
            << R"(","type":"Ailu::WidgetAsset"},
                {"guid":")" << kSceneAssetGuidText << R"(","path":")" << kSceneAssetPath
            << R"(","type":"Ailu::SceneManagement::Scene"},
                {"guid":")" << kHudTextureGuidText << R"(","path":")" << kHudTextureAssetPath
            << R"(","type":"Ailu::Render::Texture2D"},
                {"guid":")" << kPauseMenuGuidText << R"(","path":")" << kPauseMenuPath
            << R"(","type":"Ailu::WidgetAsset"},
                {"guid":")" << kHudScriptGuidText << R"(","path":")" << kHudScriptPath
            << R"(","type":"Ailu::ScriptAsset"}
            ]})";
    }
    return result;
}


