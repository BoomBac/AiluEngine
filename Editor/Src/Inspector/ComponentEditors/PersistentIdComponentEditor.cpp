#include "Inspector/ComponentEditors/PersistentIdComponentEditor.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Scene/Component.h"

#include "Ext/imgui/imgui.h"

using namespace Ailu;
using namespace Ailu::UI;

namespace Ailu
{
    namespace Editor
    {
        void PersistentIdComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *comp = context.GetComponent<ECS::PersistentIdComponent>();
            if (comp == nullptr || context._content == nullptr)
                return;

            // 只读展示 GUID，不提供编辑入口。
            auto *header = context._content->AddChild<UI::HorizontalBox>();
            auto *label = header->AddChild<UI::Text>("GUID");
            ApplyEditorTextColor(label, true);
            label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            auto *copy_btn = header->AddChild<UI::Button>("Copy");
            copy_btn->Name("CopyPersistentId");
            copy_btn->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                .Size({44.0f, 22.0f});
            auto *value = context._content->AddChild<UI::Text>(comp->_guid.ToString());
            value->SetFontRole(UI::EUIFontRole::kMonospace);
            value->FontSize(10.0f);
            value->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            const String guid_str = comp->_guid.ToString();
            copy_btn->OnMouseClick() += [guid_str](UI::UIEvent &e)
            {
                ImGui::SetClipboardText(guid_str.c_str());
                e._is_handled = true;
            };
        }

        void PersistentIdComponentEditor::Refresh(ComponentEditorContext &context)
        {
        }
    }// namespace Editor
}// namespace Ailu
