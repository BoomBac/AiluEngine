#include "Inspector/ComponentEditors/LightProbeComponentEditor.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Scene/Components/GIComponents.h"

using namespace Ailu;
using namespace Ailu::UI;

namespace Ailu
{
    namespace Editor
    {
        void LightProbeComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *comp = context.GetComponent<ECS::CLightProbe>();
            if (comp == nullptr || context._content == nullptr)
                return;

            const ComponentEditorContext editor_context = context;
            auto btn = context._content->AddChild<Button>();
            btn->SetText("Update Probe");
            btn->OnMouseClick() += [editor_context](UIEvent &e)
            {
                if (auto *probe = editor_context.ResolveComponent<ECS::CLightProbe>(); probe != nullptr)
                    probe->_is_dirty = true;
            };

            Editor::AddCheckBoxRow(context._content, "UpdateTick", comp->_is_update_every_tick)->_on_click += [editor_context](bool is_on)
            {
                if (auto *probe = editor_context.ResolveComponent<ECS::CLightProbe>(); probe != nullptr)
                {
                    probe->_is_update_every_tick = is_on;
                    editor_context.MarkSceneDirty();
                }
            };
        }
    }// namespace Editor
}// namespace Ailu
