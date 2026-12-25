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

            _edit_session.Begin(context);
            const ComponentEditorContext editor_context = context;
            auto btn = context._content->AddChild<Button>();
            btn->SetText("Update Probe");
            btn->OnMouseClick() += [editor_context](UIEvent &)
            {
                if (auto *probe = editor_context.ResolveComponent<ECS::CLightProbe>(); probe != nullptr)
                    probe->_is_dirty = true;
            };

            Editor::AddCheckBoxRow(context._content, "UpdateTick", comp->_is_update_every_tick)->_on_click += [this, editor_context](bool is_on)
            {
                EditComponentMember<ECS::CLightProbe>(_edit_session, editor_context, "is_update_every_tick", "UpdateTick", false,
                    &ECS::CLightProbe::_is_update_every_tick, [is_on](bool &field) { field = is_on; });
            };
            _edit_session.BindContent(context._content);
        }
    }// namespace Editor
}// namespace Ailu
