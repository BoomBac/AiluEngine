#pragma once

#include "Automation/AutomationTypes.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/SceneLifetimeReference.h"
#include "Vfx/VfxSystem.h"

namespace Ailu::UI
{
    class InputBlock;
    class ObjectAssetDropdown;
    class CheckBox;
    class Text;
}// namespace Ailu::UI

namespace Ailu::Editor
{
    class VfxComponentEditor final : public IComponentEditor
    {
    public:
        ~VfxComponentEditor() override;
        void Build(ComponentEditorContext &context) override;
        void Refresh(ComponentEditorContext &context) override;

    private:
        SceneManagement::Scene *ResolveScene() const;
        void Write(const String &path, AutomationValue value);
        void Control(ECS::EVfxPlaybackAction action);
        void CommitNumber(UI::InputBlock *input, const String &path, bool integer);
        void SetError(String message);

        std::shared_ptr<u8> _callback_lifetime = std::make_shared<u8>(0u);
        ComponentEditorContext _context;
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_lifetime;
        UI::ObjectAssetDropdown *_asset = nullptr;
        UI::InputBlock *_seed = nullptr;
        UI::InputBlock *_speed = nullptr;
        UI::CheckBox *_seed_override = nullptr;
        UI::CheckBox *_play_on_awake = nullptr;
        UI::CheckBox *_auto_destroy = nullptr;
        UI::CheckBox *_visible = nullptr;
        UI::Text *_status = nullptr;
        UI::Text *_error_text = nullptr;
        String _error;
    };
}// namespace Ailu::Editor
