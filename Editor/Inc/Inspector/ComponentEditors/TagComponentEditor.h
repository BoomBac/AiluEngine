#pragma once
#ifndef TAG_COMPONENT_EDITOR_H
#define TAG_COMPONENT_EDITOR_H
#include "Inspector/IComponentEditor.h"
#include "Inspector/ComponentEditCommand.h"

namespace Ailu::Editor
{
    class TagComponentEditor final : public IComponentEditor
    {
    public:
        void Build(ComponentEditorContext &context) override;
        void BuildCompact(ComponentEditorContext &context);
    private:
        void BuildLayout(ComponentEditorContext &context, bool compact);
        ComponentEditSession _edit_session;
    };
}
#endif
