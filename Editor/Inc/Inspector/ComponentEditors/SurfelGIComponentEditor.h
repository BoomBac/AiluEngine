#pragma once
#ifndef INSPECTOR_COMPONENTEDITORS_SURFELGICOMPONENTEDITOR_H
#define INSPECTOR_COMPONENTEDITORS_SURFELGICOMPONENTEDITOR_H

#include "Inspector/IComponentEditor.h"

namespace Ailu::UI
{
    class Text;
}

namespace Ailu::Render
{
    class SurfelGIFeature;
}

namespace Ailu::Editor
{
    class SurfelGIComponentEditor final : public IComponentEditor
    {
    public:
        void Build(ComponentEditorContext &context) override;
        void Refresh(ComponentEditorContext &context) override;

    private:
        void RefreshStaticStatus(Render::SurfelGIFeature *feature);

        UI::Text *_static_state = nullptr;
        UI::Text *_static_counts = nullptr;
        UI::Text *_static_time = nullptr;
        UI::Text *_static_detail = nullptr;
    };
}

#endif // INSPECTOR_COMPONENTEDITORS_SURFELGICOMPONENTEDITOR_H
