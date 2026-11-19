#include "Inspector/ComponentEditors/SurfelGIComponentEditor.h"

#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Render/Features/SurfelGI.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Ailu::Editor
{
    namespace
    {
        Render::SurfelGIFeature *FindSurfelGIFeature()
        {
            auto *pipeline = Render::RenderPipeline::Instance();
            auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
            if (renderer == nullptr)
                return nullptr;
            for (Render::RenderFeature *feature : renderer->GetFeatures())
            {
                if (feature != nullptr && feature->Name() == "SurfelGI")
                    return static_cast<Render::SurfelGIFeature *>(feature);
            }
            return nullptr;
        }

        void AddReadOnlyStatusRow(UI::UIElement *parent, const String &label, const String &value, bool muted)
        {
            UI::HorizontalBox *status_box = nullptr;
            AddPropertyRow(parent, label, &status_box);
            auto *status_label = status_box->AddChild<UI::Text>(value);
            ApplyEditorTextColor(status_label, muted);
            status_label->FontSize(11.5f);
            status_label->GetStyleOverride().SetFontRole(UI::EUIFontRole::kMonospace);
            status_label->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight)
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.0f);
        }
    }// namespace

    void SurfelGIComponentEditor::Build(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::SurfelGIComponent>();
        if (component == nullptr || context._content == nullptr)
            return;
        const ComponentEditorContext editor_context = context;
        Render::SurfelGIFeature *surfel_feature = FindSurfelGIFeature();

        auto *enabled = AddCheckBoxRow(context._content, "Enabled", component->_enabled);
        enabled->_on_click += [component, editor_context](bool value)
        {
            component->_enabled = value;
            editor_context.MarkSceneDirty();
        };

        AddReadOnlyStatusRow(context._content, "GI Status", "Not Implemented (GI Removed)", true);

        if (surfel_feature != nullptr)
        {
            const u32 fixture_count = surfel_feature->DebugSource().PointCount();
            const String status_text = fixture_count == 0u
                ? "Empty (0 pts, 0 B)"
                : std::format("Fixture ({} pts, {} B; Debug Only)", fixture_count,
                              surfel_feature->DebugSource().Capacity() * sizeof(Render::SurfelDebugData));
            AddReadOnlyStatusRow(context._content, "Debug Source", status_text, fixture_count == 0u);

            AddButtonRow(context._content, "Fixture", "Load Fixture")->OnMouseClick() +=
                [component, editor_context](UI::UIEvent &)
            {
                if (auto *feature = FindSurfelGIFeature())
                {
                    Vector3f anchor = Vector3f::kZero;
                    if (editor_context._scene != nullptr && editor_context._entity != ECS::kInvalidEntity)
                    {
                        if (const auto *tx = editor_context._scene->GetRegister().GetComponent<ECS::TransformComponent>(
                                editor_context._entity))
                            anchor = tx->_position;
                    }
                    feature->LoadDefaultDebugFixture(anchor);
                    component->_debug_draw_surfels = true;
                    editor_context.RequestRebuild();
                }
            };
            AddButtonRow(context._content, "Fixture", "Clear Fixture")->OnMouseClick() +=
                [editor_context](UI::UIEvent &)
            {
                if (auto *feature = FindSurfelGIFeature())
                {
                    feature->ClearDebugFixture();
                    editor_context.RequestRebuild();
                }
            };
        }

        auto *draw_surfels = AddCheckBoxRow(context._content, "Draw Surfels", component->_debug_draw_surfels);
        draw_surfels->_on_click += [component, editor_context](bool value)
        {
            component->_debug_draw_surfels = value;
            editor_context.MarkSceneDirty();
        };

        auto *opaque_disks = AddCheckBoxRow(context._content, "Opaque Disks", component->_debug_opaque_disks);
        opaque_disks->_on_click += [component, editor_context](bool value)
        {
            component->_debug_opaque_disks = value;
            editor_context.MarkSceneDirty();
        };

        auto *debug_coverage = AddCheckBoxRow(context._content, "Coverage", component->_debug_coverage);
        debug_coverage->_on_click += [component, editor_context](bool value)
        {
            component->_debug_coverage = value;
            editor_context.MarkSceneDirty();
        };

        auto *draw_tile_grid = AddCheckBoxRow(context._content, "Tile Grid (16px)",
                                              component->_debug_draw_tile_grid);
        draw_tile_grid->_on_click += [component](bool value)
        {
            component->_debug_draw_tile_grid = value;
        };

        auto *lighting_mode_dropdown = AddDropdownRow(
            context._content, "Lighting Debug Mode",
            {"Cascade / Status", "Fixture Irradiance", "Fixture Sample Count", "Fixture Update Age"});
        lighting_mode_dropdown->SetSelectedIndex(static_cast<i32>(std::min(component->_debug_lighting_mode, 3u)), false);
        lighting_mode_dropdown->_on_selected_changed += [component, editor_context](i32 index)
        {
            component->_debug_lighting_mode = static_cast<u32>(std::clamp(index, 0, 3));
            editor_context.MarkSceneDirty();
        };

        auto *show_irradiance = AddCheckBoxRow(context._content, "Debug Irradiance",
                                               component->_debug_show_irradiance);
        show_irradiance->_on_click += [component, editor_context](bool value)
        {
            component->_debug_show_irradiance = value;
            editor_context.MarkSceneDirty();
        };
        AddFloatInputRow(context._content, "Exposure",
                         std::format("{:.2f}", component->_debug_irradiance_exposure), [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            component->_debug_irradiance_exposure = std::clamp(value, 0.0f, 100.0f);
            editor_context.MarkSceneDirty();
        });

        AddFloatInputRow(context._content, "Cascade", std::to_string(component->_debug_cascade),
                         [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            component->_debug_cascade = static_cast<i32>(std::clamp(std::round(static_cast<double>(value)), -1.0, 4.0));
            editor_context.MarkSceneDirty();
        });

        auto *legacy_panel = context._content->AddChild<UI::CollapsibleView>("Legacy (Not Implemented / No Effect)");
        legacy_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        legacy_panel->SetCollapsed(true);
        auto *legacy_content = static_cast<UI::VerticalBox *>(legacy_panel->GetContent()->AddChild<UI::VerticalBox>());
        legacy_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));

        AddReadOnlyStatusRow(legacy_content, "Note", "No runtime effect; kept for asset compat", true);

        AddFloatInputRow(legacy_content, "Base Cell Size", std::format("{:.3f}", component->_base_cell_size),
                         [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            component->_base_cell_size = std::clamp(value, 0.001f, 10.0f);
            editor_context.MarkSceneDirty();
        });
        AddFloatInputRow(legacy_content, "Cascade Count", std::to_string(component->_cascade_count),
                         [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            component->_cascade_count = static_cast<u32>(std::clamp(std::round(static_cast<double>(value)), 1.0, 5.0));
            editor_context.MarkSceneDirty();
        });
        AddFloatInputRow(legacy_content, "Grid Resolution", std::to_string(component->_grid_resolution),
                         [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            component->_grid_resolution = static_cast<u32>(
                std::clamp(std::round(static_cast<double>(value)), 8.0, 128.0));
            editor_context.MarkSceneDirty();
        });
        AddFloatInputRow(legacy_content, "Target Pixel Radius",
                         std::format("{:.2f}", component->_target_pixel_radius), [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            component->_target_pixel_radius = std::clamp(value, 1.0f, 64.0f);
            editor_context.MarkSceneDirty();
        });
        AddFloatSliderRow(legacy_content, "Spawn Coverage Threshold", 0.0f, 1.0f,
                          component->_spawn_coverage_threshold,
                          [component, editor_context](f32 value)
        {
            component->_spawn_coverage_threshold = std::clamp(value, 0.0f, 1.0f);
            editor_context.MarkSceneDirty();
        });
        AddFloatSliderRow(legacy_content, "Spawn Spacing Scale", 0.5f, 3.0f,
                          component->_spawn_spacing_scale,
                          [component, editor_context](f32 value)
        {
            component->_spawn_spacing_scale = std::clamp(value, 0.5f, 3.0f);
            editor_context.MarkSceneDirty();
        });
        AddFloatInputRow(legacy_content, "Max Spawn Per Frame", std::to_string(component->_max_spawn_per_frame),
                         [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            component->_max_spawn_per_frame = static_cast<u32>(
                std::clamp(std::round(static_cast<double>(value)), 1.0, 4096.0));
            editor_context.MarkSceneDirty();
        });
        auto *lighting_enabled = AddCheckBoxRow(legacy_content, "Lighting (Not Implemented)", component->_lighting_enabled);
        lighting_enabled->_on_click += [component, editor_context](bool value)
        {
            component->_lighting_enabled = value;
            editor_context.MarkSceneDirty();
        };
        AddFloatInputRow(legacy_content, "Rays Per Surfel", std::to_string(component->_rays_per_surfel),
                         [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            component->_rays_per_surfel = static_cast<u32>(
                std::clamp(std::round(static_cast<double>(value)), 1.0, 8.0));
            editor_context.MarkSceneDirty();
        });
        AddFloatInputRow(legacy_content, "Lighting Updates Per Frame",
                         std::to_string(component->_max_lighting_updates_per_frame),
                         [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            component->_max_lighting_updates_per_frame = static_cast<u32>(
                std::clamp(std::round(static_cast<double>(value)), 1.0, 4096.0));
            editor_context.MarkSceneDirty();
        });
        AddFloatInputRow(legacy_content, "Lighting Max Ray Distance",
                         std::format("{:.2f}", component->_lighting_max_ray_distance),
                         [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            component->_lighting_max_ray_distance = std::max(value, 0.01f);
            editor_context.MarkSceneDirty();
        });
        AddFloatSliderRow(legacy_content, "Spawn Normal Threshold", 0.0f, 1.0f,
                          component->_spawn_normal_threshold,
                          [component, editor_context](f32 value)
        {
            component->_spawn_normal_threshold = std::clamp(value, 0.0f, 1.0f);
            editor_context.MarkSceneDirty();
        });
        AddFloatSliderRow(legacy_content, "Blue Noise Strength", 0.0f, 1.0f,
                          component->_blue_noise_strength,
                          [component, editor_context](f32 value)
        {
            component->_blue_noise_strength = std::clamp(value, 0.0f, 1.0f);
            editor_context.MarkSceneDirty();
        });
        AddFloatInputRow(legacy_content, "Max Surfel Count", std::to_string(component->_max_surfel_count),
                         [component, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const double max_count = static_cast<double>(std::numeric_limits<u32>::max());
            component->_max_surfel_count = static_cast<u32>(
                std::clamp(std::round(static_cast<double>(value)), 1.0, max_count));
            editor_context.MarkSceneDirty();
        });
    }

    void SurfelGIComponentEditor::Refresh(ComponentEditorContext &)
    {
    }
}
