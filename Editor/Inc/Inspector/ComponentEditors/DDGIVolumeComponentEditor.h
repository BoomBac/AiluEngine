#pragma once
#ifndef INSPECTOR_COMPONENTEDITORS_DDGIVOLUMECOMPONENTEDITOR_H
#define INSPECTOR_COMPONENTEDITORS_DDGIVOLUMECOMPONENTEDITOR_H

#include "Inspector/IComponentEditor.h"
#include "Inspector/ComponentEditCommand.h"

namespace Ailu::Editor
{
    class DDGIVolumeComponentEditor final : public IComponentEditor
    {
    public:
        void Build(ComponentEditorContext &context) override;
        void Refresh(ComponentEditorContext &context) override;

    private:
        ComponentEditSession _edit_session;
    };
}

#endif // INSPECTOR_COMPONENTEDITORS_DDGIVOLUMECOMPONENTEDITOR_H
