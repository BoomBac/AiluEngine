#pragma once
#ifndef INSPECTOR_COMPONENTEDITORS_SURFELGICOMPONENTEDITOR_H
#define INSPECTOR_COMPONENTEDITORS_SURFELGICOMPONENTEDITOR_H

#include "Inspector/IComponentEditor.h"
#include "Inspector/ComponentEditCommand.h"
#include "Framework/Core/String.h"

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
        void RefreshReferenceStatus(Render::SurfelGIFeature *feature);

        UI::Text *_static_state = nullptr;
        UI::Text *_static_counts = nullptr;
        UI::Text *_static_time = nullptr;
        UI::Text *_static_detail = nullptr;
        UI::Text *_gi_status = nullptr;
        UI::Text *_reference_state = nullptr;
        UI::Text *_reference_counts = nullptr;
        UI::Text *_reference_time = nullptr;
        UI::Text *_reference_range = nullptr;
        UI::Text *_reference_errors = nullptr;
        UI::Text *_reference_provenance = nullptr;
        UI::Text *_reference_export_status = nullptr;
        String _reference_csv_path;
        String _reference_json_path;
        ComponentEditSession _edit_session;
    };
}

#endif // INSPECTOR_COMPONENTEDITORS_SURFELGICOMPONENTEDITOR_H
