#ifndef INSPECTOR_COMPONENTEDITORS_ENVIRONMENTCOMPONENTEDITOR_H
#define INSPECTOR_COMPONENTEDITORS_ENVIRONMENTCOMPONENTEDITOR_H

#include "Inspector/IComponentEditor.h"
#include "Inspector/ComponentEditCommand.h"
#include "Scene/Components/EnvironmentComponents.h"

namespace Ailu::Editor
{
    class EnvironmentComponentEditor final : public IComponentEditor
    {
    public:
        void Build(ComponentEditorContext &context) override;
        bool NeedsRebuild(const ComponentEditorContext &context) const override;

    private:
        ComponentEditSession _edit_session;
        ECS::EEnvironmentSource _cached_source = ECS::EEnvironmentSource::kProceduralSky;
        u32 _cached_cloud_region_count = 0u;
        u32 _cached_cloud_region_selection = 0u;
        u32 _cached_cloud_coverage_mode = 0u;
        u32 _cached_coverage_remap_mode = 0u;
        f32 _cached_coverage_remap_min = 0.0f;
        f32 _cached_coverage_remap_max = 1.0f;
        Guid _cached_cloud_coverage_texture = Guid::EmptyGuid();
        Guid _cached_default_weather_preset = Guid::EmptyGuid();
        Guid _cached_aerosol_weather_texture = Guid::EmptyGuid();
    };
}

#endif // INSPECTOR_COMPONENTEDITORS_ENVIRONMENTCOMPONENTEDITOR_H
