#include "Framework/Common/StringUtils.h"
#include "Inspector/ComponentEditors/SurfelGIComponentEditor.h"

#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "EditorApp.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Render/Features/Surfel/SurfelGI.h"
#include "Render/LightTransport/SurfelReferenceFill.h"
#include "Render/GraphicsContext.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Scene/Components/GIComponents.h"
#include "Scene/Scene.h"
#include "Scene/SceneLifetimeReference.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>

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

        UI::Text *AddReadOnlyStatusRow(UI::UIElement *parent, const String &label, const String &value, bool muted)
        {
            UI::HorizontalBox *status_box = nullptr;
            AddPropertyRow(parent, label, &status_box);
            auto *status_label = status_box->AddChild<UI::Text>(value);
            ApplyEditorTextColor(status_label, muted);
            status_label->FontSize(11.5f);
            status_label->GetStyleOverride().SetFontRole(UI::EUIFontRole::kMonospace);
            status_label->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(UI::EAlignment::kRight)
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.0f);
            return status_label;
        }

        String CompactStatus(const String &value, size_t max_length = 22u)
        {
            if (value.size() <= max_length)
                return value;
            return value.substr(0u, max_length - 3u) + "...";
        }

        String FormatVec3(const Vector3f &value)
        {
            return std::format("{:.3f}, {:.3f}, {:.3f}", value.x, value.y, value.z);
        }

        f32 Vec3Axis(const Vector3f &value, int axis)
        {
            return axis == 0 ? value.x : axis == 1 ? value.y : value.z;
        }

        void SetVec3Axis(Vector3f &value, int axis, f32 component)
        {
            if (axis == 0) value.x = component;
            else if (axis == 1) value.y = component;
            else value.z = component;
        }

        i32 ReferenceModeIndex(Render::LightTransport::ESurfelReferenceMode mode)
        {
            switch (mode)
            {
            case Render::LightTransport::ESurfelReferenceMode::kManualConstant: return 0;
            case Render::LightTransport::ESurfelReferenceMode::kAnalyticGradient: return 1;
            case Render::LightTransport::ESurfelReferenceMode::kCpuReference: return 2;
            }
            return 0;
        }

        const char *ReferenceModeName(Render::LightTransport::ESurfelReferenceMode mode)
        {
            switch (mode)
            {
            case Render::LightTransport::ESurfelReferenceMode::kManualConstant: return "ManualConstant";
            case Render::LightTransport::ESurfelReferenceMode::kAnalyticGradient: return "AnalyticGradient";
            case Render::LightTransport::ESurfelReferenceMode::kCpuReference: return "CpuReference";
            }
            return "Unknown";
        }

        void SetStatusText(UI::Text *text, const String &value)
        {
            if (text != nullptr && text->GetText() != value)
                text->SetText(value, false);
        }

        bool IsEditorContextCurrent(const ComponentEditorContext &context, const SceneManagement::Scene *scene,
                                    const std::weak_ptr<SceneManagement::SceneLifetimeReference> &scene_lifetime)
        {
            const auto lifetime = scene_lifetime.lock();
            return scene != nullptr && lifetime != nullptr && lifetime->_scene == scene &&
                   (!context._is_current || context._is_current());
        }
    }// namespace

    void SurfelGIComponentEditor::Build(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::SurfelGIComponent>();
        if (component == nullptr || context._content == nullptr)
            return;
        auto submission_pause = Render::GraphicsContext::Get().PauseSubmission();
        Application::Get().WaitForPendingRenderFrame();
        _edit_session.Begin(context);
        const ComponentEditorContext editor_context = context;
        Render::SurfelGIFeature *surfel_feature = FindSurfelGIFeature();
        const auto scene = context._scene;
        const auto entity = context._entity;
        const auto scene_lifetime = scene != nullptr ? scene->LifetimeReference()
                                                     : std::weak_ptr<SceneManagement::SceneLifetimeReference>{};

        auto *enabled = AddCheckBoxRow(context._content, "Enabled", component->_enabled);
        enabled->_on_click += [this, editor_context](bool value)
        {
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "enabled", "Enabled", false,
                &ECS::SurfelGIComponent::_enabled, [value](bool &field) { field = value; });
        };

        _gi_status = AddReadOnlyStatusRow(context._content, "GI Status", "Checking feature", true);
        _gi_status->Name("SurfelGIStatus");

        _static_state = AddReadOnlyStatusRow(context._content, "CPU Static", "Not built", true);
        _static_counts = AddReadOnlyStatusRow(context._content, "Candidates / Surfels", "0 / 0", true);
        _static_time = AddReadOnlyStatusRow(context._content, "Build Time", "-", true);
        _static_detail = AddReadOnlyStatusRow(context._content, "Build Detail", "-", true);
        RefreshStaticStatus(surfel_feature);

        if (surfel_feature != nullptr)
        {
            auto &placement_config = surfel_feature->StaticPlacementConfig();
            AddFloatInputRow(context._content, "Sample Spacing", std::format("{:.4f}", placement_config._sample_spacing),
                             [editor_context, scene, scene_lifetime](f32 value)
            {
                if (!std::isfinite(value) || value < 1e-6f ||
                    !IsEditorContextCurrent(editor_context, scene, scene_lifetime))
                    return;
                if (auto *feature = FindSurfelGIFeature())
                    feature->StaticPlacementConfig()._sample_spacing = value;
            });
            AddReadOnlyStatusRow(context._content, "Seed", std::to_string(placement_config._seed), true);
            auto *rebuild = AddButtonRow(context._content, "CPU Static", "Rebuild Surfels");
            rebuild->Name("SurfelCpuStaticRebuild");
            rebuild->OnMouseClick() += [this, editor_context, scene, entity, scene_lifetime](UI::UIEvent &)
            {
                if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime))
                    return;

                auto submission_pause = Render::GraphicsContext::Get().PauseSubmission();
                Application::Get().WaitForPendingRenderFrame();
                if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime))
                    return;
                auto *component = scene->GetRegister().GetComponent<ECS::SurfelGIComponent>(entity);
                if (component == nullptr)
                    return;
                auto *feature = FindSurfelGIFeature();
                if (feature == nullptr)
                {
                    LOG_WARNING("CPU Surfel rebuild requested, but SurfelGI feature is unavailable");
                    SetStatusText(_static_state, "Feature unavailable");
                    return;
                }

                const bool success = feature->RebuildStatic(*scene);
                if (success)
                {
                    component->_debug_draw_surfels = true;
                    component->_debug_show_irradiance = false;
                    component->_debug_lighting_mode = 0u;
                    editor_context.MarkSceneDirty();
                }
                RefreshStaticStatus(feature);
                editor_context.RequestRebuild();
            };

            AddFloatInputRow(context._content, "Disk Radius", std::format("{:.4f}", surfel_feature->StaticDebugDiskRadius()),
                             [editor_context, scene, scene_lifetime](f32 value)
            {
                if (!std::isfinite(value) || value <= 0.0f ||
                    !IsEditorContextCurrent(editor_context, scene, scene_lifetime))
                    return;
                auto submission_pause = Render::GraphicsContext::Get().PauseSubmission();
                Application::Get().WaitForPendingRenderFrame();
                if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime))
                    return;
                if (auto *feature = FindSurfelGIFeature())
                    feature->SetStaticDebugDiskRadius(value);
            });

            const u32 fixture_count = surfel_feature->DebugSource().PointCount();
            const String status_text = fixture_count == 0u
                ? "Empty (0 pts, 0 B)"
                : (surfel_feature->StaticBuildStats()._has_result
                    ? std::format("CPU Static ({} pts)", fixture_count)
                    : std::format("Fixture ({} pts, {} B; Debug Only)", fixture_count,
                                  surfel_feature->DebugSource().Capacity() * sizeof(Render::SurfelDebugData)));
            AddReadOnlyStatusRow(context._content, "Debug Source", status_text, fixture_count == 0u);

            AddButtonRow(context._content, "Fixture", "Load Fixture")->OnMouseClick() +=
                [editor_context](UI::UIEvent &)
            {
                auto *surfel = editor_context.ResolveComponent<ECS::SurfelGIComponent>();
                if (surfel == nullptr)
                    return;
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
                    surfel->_debug_draw_surfels = true;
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

        auto *reference_panel = context._content->AddChild<UI::CollapsibleView>("Reference Lighting");
        reference_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *reference_content = static_cast<UI::VerticalBox *>(reference_panel->GetContent()->AddChild<UI::VerticalBox>());
        reference_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));

        const Render::LightTransport::SurfelReferenceSettings default_reference_config;
        const auto reference_config = surfel_feature != nullptr ? surfel_feature->ReferenceConfig() : default_reference_config;
        const auto mode_names = Vector<String>{"Manual Constant", "Analytic Gradient", "CPU Reference"};
        auto *reference_mode = AddDropdownRow(reference_content, "Fill Mode", mode_names);
        reference_mode->Name("SurfelReferenceMode");
        const i32 mode_index = ReferenceModeIndex(reference_config._mode);
        reference_mode->SetSelectedIndex(mode_index, false);

        auto *manual_panel = reference_content->AddChild<UI::CollapsibleView>("Manual Constant");
        manual_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *manual_content = static_cast<UI::VerticalBox *>(manual_panel->GetContent()->AddChild<UI::VerticalBox>());
        manual_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
        const auto manual_inputs = AddVec3InputRow(manual_content, "Linear Irradiance",
            std::format("{:.3f}", reference_config._manual_irradiance.x),
            std::format("{:.3f}", reference_config._manual_irradiance.y),
            std::format("{:.3f}", reference_config._manual_irradiance.z),
            [editor_context, scene, scene_lifetime](int axis, f32 value)
            {
                if (!std::isfinite(value) || !IsEditorContextCurrent(editor_context, scene, scene_lifetime))
                    return;
                if (auto *feature = FindSurfelGIFeature())
                    SetVec3Axis(feature->ReferenceConfig()._manual_irradiance, axis, value);
            });
        constexpr const char *kManualIrradianceNames[] = {
            "SurfelManualIrradianceX", "SurfelManualIrradianceY", "SurfelManualIrradianceZ"};
        for (int axis = 0; axis < 3; ++axis)
            manual_inputs[axis]->Name(kManualIrradianceNames[axis]);

        auto *gradient_panel = reference_content->AddChild<UI::CollapsibleView>("Analytic Gradient");
        gradient_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *gradient_content = static_cast<UI::VerticalBox *>(gradient_panel->GetContent()->AddChild<UI::VerticalBox>());
        gradient_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
        auto *gradient_axis = AddDropdownRow(gradient_content, "World Axis", {"X", "Y", "Z"});
        gradient_axis->Name("SurfelGradientAxis");
        const i32 gradient_axis_index = std::abs(reference_config._gradient_axis.x) > 0.5f ? 0 :
            std::abs(reference_config._gradient_axis.y) > 0.5f ? 1 : 2;
        gradient_axis->SetSelectedIndex(gradient_axis_index, false);
        gradient_axis->_on_selected_changed += [editor_context, scene, scene_lifetime](i32 index)
        {
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            if (auto *feature = FindSurfelGIFeature())
            {
                Vector3f axis(0.0f, 0.0f, 0.0f);
                SetVec3Axis(axis, std::clamp(index, 0, 2), 1.0f);
                feature->ReferenceConfig()._gradient_axis = axis;
            }
        };
        const auto gradient_scale_inputs = AddVec3InputRow(gradient_content, "Scale",
            std::format("{:.3f}", reference_config._gradient_scale.x),
            std::format("{:.3f}", reference_config._gradient_scale.y),
            std::format("{:.3f}", reference_config._gradient_scale.z),
            [editor_context, scene, scene_lifetime](int axis, f32 value)
            {
                if (!std::isfinite(value) || !IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
                if (auto *feature = FindSurfelGIFeature())
                    SetVec3Axis(feature->ReferenceConfig()._gradient_scale, axis, value);
            });
        constexpr const char *kGradientScaleNames[] = {"SurfelGradientScaleX", "SurfelGradientScaleY", "SurfelGradientScaleZ"};
        for (int axis = 0; axis < 3; ++axis)
            gradient_scale_inputs[axis]->Name(kGradientScaleNames[axis]);
        const auto gradient_offset_inputs = AddVec3InputRow(gradient_content, "Offset",
            std::format("{:.3f}", reference_config._gradient_offset.x),
            std::format("{:.3f}", reference_config._gradient_offset.y),
            std::format("{:.3f}", reference_config._gradient_offset.z),
            [editor_context, scene, scene_lifetime](int axis, f32 value)
            {
                if (!std::isfinite(value) || !IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
                if (auto *feature = FindSurfelGIFeature())
                    SetVec3Axis(feature->ReferenceConfig()._gradient_offset, axis, value);
            });
        constexpr const char *kGradientOffsetNames[] = {"SurfelGradientOffsetX", "SurfelGradientOffsetY", "SurfelGradientOffsetZ"};
        for (int axis = 0; axis < 3; ++axis)
            gradient_offset_inputs[axis]->Name(kGradientOffsetNames[axis]);

        auto *cpu_panel = reference_content->AddChild<UI::CollapsibleView>("CPU Reference");
        cpu_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *cpu_content = static_cast<UI::VerticalBox *>(cpu_panel->GetContent()->AddChild<UI::VerticalBox>());
        cpu_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
        auto *profile_dropdown = AddDropdownRow(cpu_content, "Profile", {"Opaque GGX Single Scatter", "Lambert Reference"});
        profile_dropdown->Name("SurfelReferenceProfile");
        profile_dropdown->SetSelectedIndex(reference_config._profile == Render::LightTransport::ECpuIrradianceProfile::kLambertReference ? 1 : 0,
                                           false);
        profile_dropdown->_on_selected_changed += [editor_context, scene, scene_lifetime](i32 index)
        {
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            if (auto *feature = FindSurfelGIFeature())
                feature->ReferenceConfig()._profile = index == 1
                    ? Render::LightTransport::ECpuIrradianceProfile::kLambertReference
                    : Render::LightTransport::ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
        };

        const u32 current_point_count = surfel_feature != nullptr ? surfel_feature->DebugSource().PointCount() : 0u;
        const u64 effective_sample_budget = std::min(reference_config._max_total_samples,
            Render::LightTransport::kMaxSurfelReferenceTotalSamples);
        const u32 max_samples_per_surfel = current_point_count == 0u
            ? static_cast<u32>(std::min<u64>(effective_sample_budget, std::numeric_limits<u32>::max()))
            : static_cast<u32>(std::min<u64>(effective_sample_budget / current_point_count,
                                             std::numeric_limits<u32>::max()));
        auto *sample_count = AddTextInputRow(cpu_content, "Samples / Surfel",
            std::to_string(reference_config._samples_per_surfel), [this, editor_context, scene, scene_lifetime](const String &text)
            {
                if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
                const auto parsed = StringUtils::ParseUInt32(text);
                if (!parsed.has_value())
                {
                    LOG_WARNING("Invalid unsigned integer for Surfel reference samples per point: '{}'", text);
                    SetStatusText(_reference_state, "Invalid samples integer");
                    return;
                }
                if (auto *feature = FindSurfelGIFeature())
                    feature->ReferenceConfig()._samples_per_surfel = parsed.value();
            });
        sample_count->Name("SurfelReferenceSamplesPerPoint");
        if (max_samples_per_surfel > 0u)
            sample_count->SetPlaceholder(std::format("1..{} samples", max_samples_per_surfel));
        auto *seed = AddTextInputRow(cpu_content, "Seed", std::to_string(reference_config._seed),
            [this, editor_context, scene, scene_lifetime](const String &text)
            {
                if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
                const auto parsed = StringUtils::ParseUInt32(text);
                if (!parsed.has_value())
                {
                    LOG_WARNING("Invalid unsigned integer for Surfel reference seed: '{}'", text);
                    SetStatusText(_reference_state, "Invalid seed integer");
                    return;
                }
                if (auto *feature = FindSurfelGIFeature()) feature->ReferenceConfig()._seed = parsed.value();
            });
        seed->Name("SurfelReferenceSeed");
        auto *sample_budget = AddTextInputRow(cpu_content, "Total Sample Budget",
            std::to_string(reference_config._max_total_samples), [this, editor_context, scene, scene_lifetime](const String &text)
            {
                if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
                const auto parsed = StringUtils::ParseUInt32(text);
                if (!parsed.has_value())
                {
                    LOG_WARNING("Invalid unsigned integer for Surfel reference sample budget: '{}'", text);
                    SetStatusText(_reference_state, "Invalid sample budget integer");
                    return;
                }
                if (auto *feature = FindSurfelGIFeature())
                    feature->ReferenceConfig()._max_total_samples = parsed.value();
            });
        sample_budget->Name("SurfelReferenceTotalSampleBudget");
        AddFloatInputRow(cpu_content, "Max Ray Distance", std::format("{:.2f}", reference_config._max_distance),
            [editor_context, scene, scene_lifetime](f32 value)
            {
                if (!std::isfinite(value) || !IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
                if (auto *feature = FindSurfelGIFeature()) feature->ReferenceConfig()._max_distance = value;
            })->Name("SurfelReferenceMaxDistance");
        AddFloatInputRow(cpu_content, "Ray Offset", std::format("{:.6f}", reference_config._ray_offset),
            [editor_context, scene, scene_lifetime](f32 value)
            {
                if (!std::isfinite(value) || !IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
                if (auto *feature = FindSurfelGIFeature()) feature->ReferenceConfig()._ray_offset = value;
            })->Name("SurfelReferenceRayOffset");
        auto *environment_nee = AddCheckBoxRow(cpu_content, "Environment NEE", reference_config._environment_nee);
        environment_nee->Name("SurfelReferenceEnvironmentNee");
        environment_nee->_on_click += [editor_context, scene, scene_lifetime](bool value)
        {
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            if (auto *feature = FindSurfelGIFeature()) feature->ReferenceConfig()._environment_nee = value;
        };
        auto *environment_enabled = AddCheckBoxRow(cpu_content, "Constant Environment", reference_config._environment_enabled);
        environment_enabled->Name("SurfelReferenceEnvironmentEnabled");
        environment_enabled->_on_click += [editor_context, scene, scene_lifetime](bool value)
        {
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            if (auto *feature = FindSurfelGIFeature()) feature->ReferenceConfig()._environment_enabled = value;
        };
        const auto environment_inputs = AddVec3InputRow(cpu_content, "Environment RGB",
            std::format("{:.3f}", reference_config._constant_environment.x),
            std::format("{:.3f}", reference_config._constant_environment.y),
            std::format("{:.3f}", reference_config._constant_environment.z),
            [editor_context, scene, scene_lifetime](int axis, f32 value)
            {
                if (!std::isfinite(value) || value < 0.0f || !IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
                if (auto *feature = FindSurfelGIFeature())
                    SetVec3Axis(feature->ReferenceConfig()._constant_environment, axis, value);
            });
        constexpr const char *kEnvironmentNames[] = {
            "SurfelReferenceEnvironmentR", "SurfelReferenceEnvironmentG", "SurfelReferenceEnvironmentB"};
        for (int axis = 0; axis < 3; ++axis)
            environment_inputs[axis]->Name(kEnvironmentNames[axis]);

        const auto set_mode_panels = [manual_panel, gradient_panel, cpu_panel](i32 index)
        {
            manual_panel->SetCollapsed(index != 0);
            gradient_panel->SetCollapsed(index != 1);
            cpu_panel->SetCollapsed(index != 2);
        };
        set_mode_panels(mode_index);
        reference_mode->_on_selected_changed += [editor_context, scene, scene_lifetime, set_mode_panels](i32 index)
        {
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            const i32 mode = std::clamp(index, 0, 2);
            set_mode_panels(mode);
            if (auto *feature = FindSurfelGIFeature())
                feature->ReferenceConfig()._mode = mode == 0
                    ? Render::LightTransport::ESurfelReferenceMode::kManualConstant
                    : mode == 1 ? Render::LightTransport::ESurfelReferenceMode::kAnalyticGradient
                                : Render::LightTransport::ESurfelReferenceMode::kCpuReference;
        };

        if (_reference_csv_path.empty())
            _reference_csv_path = "F:/AiluEngine/TestArtifacts/SurfelReference/surfel-reference.csv";
        if (_reference_json_path.empty())
            _reference_json_path = "F:/AiluEngine/TestArtifacts/SurfelReference/surfel-reference.json";
        auto *csv_path = AddTextInputRow(reference_content, "CSV Path", _reference_csv_path,
            [this](const String &path) { _reference_csv_path = path; });
        csv_path->Name("SurfelReferenceCsvPath");
        auto *json_path = AddTextInputRow(reference_content, "JSON Path", _reference_json_path,
            [this](const String &path) { _reference_json_path = path; });
        json_path->Name("SurfelReferenceJsonPath");

        auto *fill_reference = AddButtonRow(reference_content, "Reference Fill", "Fill Current Mode");
        fill_reference->Name("SurfelReferenceFill");
        fill_reference->OnMouseClick() += [this, editor_context, scene, entity, scene_lifetime](UI::UIEvent &)
        {
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            auto submission_pause = Render::GraphicsContext::Get().PauseSubmission();
            Application::Get().WaitForPendingRenderFrame();
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            auto *component = scene->GetRegister().GetComponent<ECS::SurfelGIComponent>(entity);
            auto *feature = FindSurfelGIFeature();
            if (component == nullptr || feature == nullptr)
            {
                SetStatusText(_reference_state, "Scene or feature unavailable");
                return;
            }
            const bool display_settings_changed = !component->_debug_draw_surfels ||
                                                  !component->_debug_show_irradiance ||
                                                  component->_debug_lighting_mode != 1u;
            component->_debug_draw_surfels = true;
            component->_debug_show_irradiance = true;
            component->_debug_lighting_mode = 1u;
            if (display_settings_changed)
                editor_context.MarkSceneDirty();

            String error;
            auto progress = EditorApp::GetEditor()->GetProgressService().BeginTask("Surfel reference fill", 0u, false);
            const bool accepted = feature->FillReference(scene, error,
                [progress](u64, bool succeeded, const String &message) mutable
                {
                    if (succeeded)
                    {
                        progress.SetMessage("Surfel reference fill completed");
                        progress.Complete();
                    }
                    else if (message.find("Reference fill cancelled") != String::npos)
                    {
                        progress.SetMessage(message);
                        progress.Cancel();
                    }
                    else
                    {
                        progress.SetMessage(message);
                        progress.Fail(message);
                    }
                },
                [progress](u64 completed, u64 total) mutable
                {
                    progress.SetTotal(total);
                    progress.SetCompleted(completed);
                });
            if (!accepted)
            {
                const String message = error.empty() ? feature->ReferenceLastMessage() : error;
                progress.Fail(message);
                LOG_WARNING("Surfel reference fill request failed: {}", message);
                SetStatusText(_reference_state, error.empty() ? feature->ReferenceLastMessage() : error);
            }
            else
            {
                progress.SetMessage("Fill accepted; CPU samples are running");
                SetStatusText(_reference_state, "Running");
            }
            RefreshStaticStatus(feature);
            RefreshReferenceStatus(feature);
            editor_context.RequestRebuild();
        };

        auto *reset_reference = AddButtonRow(reference_content, "Reference Data", "Reset Fill");
        reset_reference->Name("SurfelReferenceReset");
        reset_reference->OnMouseClick() += [this, editor_context, scene, scene_lifetime](UI::UIEvent &)
        {
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            auto submission_pause = Render::GraphicsContext::Get().PauseSubmission();
            Application::Get().WaitForPendingRenderFrame();
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            if (auto *feature = FindSurfelGIFeature())
            {
                feature->ResetReference();
                RefreshReferenceStatus(feature);
                editor_context.RequestRebuild();
            }
        };

        auto *export_csv = AddButtonRow(reference_content, "Export CSV", "Write CSV");
        export_csv->Name("SurfelReferenceExportCsv");
        auto *export_json = AddButtonRow(reference_content, "Export JSON", "Write JSON");
        export_json->Name("SurfelReferenceExportJson");
        const auto export_reference = [this, editor_context, scene, scene_lifetime](const String &path)
        {
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            auto submission_pause = Render::GraphicsContext::Get().PauseSubmission();
            Application::Get().WaitForPendingRenderFrame();
            if (!IsEditorContextCurrent(editor_context, scene, scene_lifetime)) return;
            auto *feature = FindSurfelGIFeature();
            if (feature == nullptr)
            {
                SetStatusText(_reference_state, "Feature unavailable");
                return;
            }
            String error;
            std::error_code filesystem_error;
            const auto parent_path = std::filesystem::u8path(path).parent_path();
            if (!parent_path.empty()) std::filesystem::create_directories(parent_path, filesystem_error);
            const bool success = !filesystem_error && feature->ExportReference(path, error);
            if (filesystem_error)
                error = "Unable to create export directory: " + filesystem_error.message();
            RefreshReferenceStatus(feature);
            if (!success) LOG_WARNING("Surfel reference export failed: {}", error);
            SetStatusText(_reference_export_status, success ? "Exported" : CompactStatus(error, 54u));
        };
        export_csv->OnMouseClick() += [this, export_reference, csv_path](UI::UIEvent &)
        {
            export_reference(csv_path->GetContent());
        };
        export_json->OnMouseClick() += [this, export_reference, json_path](UI::UIEvent &)
        {
            export_reference(json_path->GetContent());
        };

        _reference_state = AddReadOnlyStatusRow(reference_content, "Reference State", "Not filled", true);
        _reference_state->Name("SurfelReferenceState");
        _reference_counts = AddReadOnlyStatusRow(reference_content, "Points / Samples", "0 / 0", true);
        _reference_counts->Name("SurfelReferenceCounts");
        _reference_time = AddReadOnlyStatusRow(reference_content, "Elapsed", "-", true);
        _reference_time->Name("SurfelReferenceElapsed");
        _reference_range = AddReadOnlyStatusRow(reference_content, "Irradiance RGB Min / Max", "-", true);
        _reference_range->Name("SurfelReferenceRange");
        _reference_errors = AddReadOnlyStatusRow(reference_content, "Errors / Non-finite", "0 / 0", true);
        _reference_errors->Name("SurfelReferenceErrors");
        _reference_provenance = AddReadOnlyStatusRow(reference_content, "Provenance", "-", true);
        _reference_provenance->Name("SurfelReferenceProvenance");
        _reference_export_status = AddReadOnlyStatusRow(reference_content, "Last Export", "Not exported", true);
        _reference_export_status->Name("SurfelReferenceExportStatus");
        RefreshReferenceStatus(surfel_feature);

        auto *draw_surfels = AddCheckBoxRow(context._content, "Draw Surfels", component->_debug_draw_surfels);
        draw_surfels->_on_click += [this, editor_context](bool value)
        {
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "debug_draw_surfels", "Draw Surfels", false,
                &ECS::SurfelGIComponent::_debug_draw_surfels, [value](bool &field) { field = value; });
        };

        auto *opaque_disks = AddCheckBoxRow(context._content, "Opaque Disks", component->_debug_opaque_disks);
        opaque_disks->_on_click += [this, editor_context](bool value)
        {
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "debug_opaque_disks", "Opaque Disks", false,
                &ECS::SurfelGIComponent::_debug_opaque_disks, [value](bool &field) { field = value; });
        };

        auto *debug_coverage = AddCheckBoxRow(context._content, "Coverage", component->_debug_coverage);
        debug_coverage->_on_click += [this, editor_context](bool value)
        {
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "debug_coverage", "Coverage", false,
                &ECS::SurfelGIComponent::_debug_coverage, [value](bool &field) { field = value; });
        };

        auto *draw_tile_grid = AddCheckBoxRow(context._content, "Tile Grid (16px)",
                                              component->_debug_draw_tile_grid);
        draw_tile_grid->_on_click += [editor_context](bool value)
        {
            if (auto *surfel = editor_context.ResolveComponent<ECS::SurfelGIComponent>(); surfel != nullptr)
                surfel->_debug_draw_tile_grid = value;
        };

        auto *lighting_mode_dropdown = AddDropdownRow(
            context._content, "Lighting Debug Mode",
            {"Cascade / Status", "Raw Irradiance", "Fixture Sample Count", "Fixture Update Age"});
        lighting_mode_dropdown->SetSelectedIndex(static_cast<i32>(std::min(component->_debug_lighting_mode, 3u)), false);
        lighting_mode_dropdown->_on_selected_changed += [editor_context](i32 index)
        {
            if (auto *surfel = editor_context.ResolveComponent<ECS::SurfelGIComponent>(); surfel != nullptr)
            {
                surfel->_debug_lighting_mode = static_cast<u32>(std::clamp(index, 0, 3));
                editor_context.MarkSceneDirty();
            }
        };

        auto *show_irradiance = AddCheckBoxRow(context._content, "Debug Irradiance",
                                               component->_debug_show_irradiance);
        show_irradiance->_on_click += [this, editor_context](bool value)
        {
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "debug_show_irradiance", "Debug Irradiance", false,
                &ECS::SurfelGIComponent::_debug_show_irradiance, [value](bool &field) { field = value; });
        };
        AddFloatInputRow(context._content, "Exposure",
                         std::format("{:.2f}", component->_debug_irradiance_exposure), [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const f32 next = std::clamp(value, 0.0f, 100.0f);
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "debug_irradiance_exposure", "Exposure", true,
                &ECS::SurfelGIComponent::_debug_irradiance_exposure, [next](f32 &field) { field = next; });
        });

        AddFloatInputRow(context._content, "Cascade", std::to_string(component->_debug_cascade),
                         [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const i32 next = static_cast<i32>(std::clamp(std::round(static_cast<double>(value)), -1.0, 4.0));
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "debug_cascade", "Cascade", true,
                &ECS::SurfelGIComponent::_debug_cascade, [next](i32 &field) { field = next; });
        });

        auto *legacy_panel = context._content->AddChild<UI::CollapsibleView>("Legacy Settings (No Runtime Effect)");
        legacy_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        legacy_panel->SetCollapsed(true);
        auto *legacy_content = static_cast<UI::VerticalBox *>(legacy_panel->GetContent()->AddChild<UI::VerticalBox>());
        legacy_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));

        AddReadOnlyStatusRow(legacy_content, "Note", "No runtime effect; kept for asset compat", true);

        AddFloatInputRow(legacy_content, "Base Cell Size", std::format("{:.3f}", component->_base_cell_size),
                         [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const f32 next = std::clamp(value, 0.001f, 10.0f);
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "base_cell_size", "Base Cell Size", true,
                &ECS::SurfelGIComponent::_base_cell_size, [next](f32 &field) { field = next; });
        });
        AddFloatInputRow(legacy_content, "Cascade Count", std::to_string(component->_cascade_count),
                         [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const u32 next = static_cast<u32>(std::clamp(std::round(static_cast<double>(value)), 1.0, 5.0));
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "cascade_count", "Cascade Count", true,
                &ECS::SurfelGIComponent::_cascade_count, [next](u32 &field) { field = next; });
        });
        AddFloatInputRow(legacy_content, "Grid Resolution", std::to_string(component->_grid_resolution),
                         [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const u32 next = static_cast<u32>(std::clamp(std::round(static_cast<double>(value)), 8.0, 128.0));
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "grid_resolution", "Grid Resolution", true,
                &ECS::SurfelGIComponent::_grid_resolution, [next](u32 &field) { field = next; });
        });
        AddFloatInputRow(legacy_content, "Target Pixel Radius",
                         std::format("{:.2f}", component->_target_pixel_radius), [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const f32 next = std::clamp(value, 1.0f, 64.0f);
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "target_pixel_radius", "Target Pixel Radius", true,
                &ECS::SurfelGIComponent::_target_pixel_radius, [next](f32 &field) { field = next; });
        });
        AddFloatSliderRow(legacy_content, "Spawn Coverage Threshold", 0.0f, 1.0f,
                          component->_spawn_coverage_threshold,
                          [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const f32 next = std::clamp(value, 0.0f, 1.0f);
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "spawn_coverage_threshold", "Spawn Coverage Threshold", true,
                &ECS::SurfelGIComponent::_spawn_coverage_threshold, [next](f32 &field) { field = next; });
        });
        AddFloatSliderRow(legacy_content, "Spawn Spacing Scale", 0.5f, 3.0f,
                          component->_spawn_spacing_scale,
                          [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const f32 next = std::clamp(value, 0.5f, 3.0f);
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "spawn_spacing_scale", "Spawn Spacing Scale", true,
                &ECS::SurfelGIComponent::_spawn_spacing_scale, [next](f32 &field) { field = next; });
        });
        AddFloatInputRow(legacy_content, "Max Spawn Per Frame", std::to_string(component->_max_spawn_per_frame),
                         [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const u32 next = static_cast<u32>(std::clamp(std::round(static_cast<double>(value)), 1.0, 4096.0));
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "max_spawn_per_frame", "Max Spawn Per Frame", true,
                &ECS::SurfelGIComponent::_max_spawn_per_frame, [next](u32 &field) { field = next; });
        });
        auto *lighting_enabled = AddCheckBoxRow(legacy_content, "Legacy Lighting Toggle (Unused)", component->_lighting_enabled);
        lighting_enabled->_on_click += [this, editor_context](bool value)
        {
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "lighting_enabled", "Legacy Lighting Toggle", false,
                &ECS::SurfelGIComponent::_lighting_enabled, [value](bool &field) { field = value; });
        };
        AddFloatInputRow(legacy_content, "Rays Per Surfel", std::to_string(component->_rays_per_surfel),
                         [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const u32 next = static_cast<u32>(std::clamp(std::round(static_cast<double>(value)), 1.0, 8.0));
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "rays_per_surfel", "Rays Per Surfel", true,
                &ECS::SurfelGIComponent::_rays_per_surfel, [next](u32 &field) { field = next; });
        });
        AddFloatInputRow(legacy_content, "Lighting Updates Per Frame",
                         std::to_string(component->_max_lighting_updates_per_frame),
                         [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const u32 next = static_cast<u32>(std::clamp(std::round(static_cast<double>(value)), 1.0, 4096.0));
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "max_lighting_updates", "Lighting Updates Per Frame", true,
                &ECS::SurfelGIComponent::_max_lighting_updates_per_frame, [next](u32 &field) { field = next; });
        });
        AddFloatInputRow(legacy_content, "Lighting Max Ray Distance",
                         std::format("{:.2f}", component->_lighting_max_ray_distance),
                         [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const f32 next = std::max(value, 0.01f);
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "lighting_max_ray_distance", "Lighting Max Ray Distance", true,
                &ECS::SurfelGIComponent::_lighting_max_ray_distance, [next](f32 &field) { field = next; });
        });
        AddFloatSliderRow(legacy_content, "Spawn Normal Threshold", 0.0f, 1.0f,
                          component->_spawn_normal_threshold,
                          [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const f32 next = std::clamp(value, 0.0f, 1.0f);
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "spawn_normal_threshold", "Spawn Normal Threshold", true,
                &ECS::SurfelGIComponent::_spawn_normal_threshold, [next](f32 &field) { field = next; });
        });
        AddFloatSliderRow(legacy_content, "Blue Noise Strength", 0.0f, 1.0f,
                          component->_blue_noise_strength,
                          [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const f32 next = std::clamp(value, 0.0f, 1.0f);
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "blue_noise_strength", "Blue Noise Strength", true,
                &ECS::SurfelGIComponent::_blue_noise_strength, [next](f32 &field) { field = next; });
        });
        AddFloatInputRow(legacy_content, "Max Surfel Count", std::to_string(component->_max_surfel_count),
                         [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const double max_count = static_cast<double>(std::numeric_limits<u32>::max());
            const u32 next = static_cast<u32>(std::clamp(std::round(static_cast<double>(value)), 1.0, max_count));
            EditComponentMember<ECS::SurfelGIComponent>(_edit_session, editor_context, "max_surfel_count", "Max Surfel Count", true,
                &ECS::SurfelGIComponent::_max_surfel_count, [next](u32 &field) { field = next; });
        });
        _edit_session.BindContent(context._content);
    }

    void SurfelGIComponentEditor::Refresh(ComponentEditorContext &context)
    {
        if (context._scene == nullptr || (context._is_current && !context._is_current())) return;
        auto *feature = FindSurfelGIFeature();
        RefreshStaticStatus(feature);
        RefreshReferenceStatus(feature);
    }

    void SurfelGIComponentEditor::RefreshStaticStatus(Render::SurfelGIFeature *feature)
    {
        if (feature == nullptr)
        {
            SetStatusText(_static_state, "Feature unavailable");
            SetStatusText(_static_counts, "0 / 0");
            SetStatusText(_static_time, "-");
            SetStatusText(_static_detail, "-");
            return;
        }

        const auto &stats = feature->StaticBuildStats();
        const String state = !stats._has_result
            ? (stats._message == "Scene changed; rebuild" ? "Scene changed" :
               (stats._message == "Not built" ? "Not built" : "Build failed"))
            : (stats._last_build_succeeded ? "Ready" : "Failed (old kept)");
        SetStatusText(_static_state, state);
        SetStatusText(_static_counts,
                      std::format("{} / {}", stats._candidates._candidate_count, feature->DebugSource().PointCount()));
        SetStatusText(_static_time, std::format("{:.1f} ms", stats._total_ms));
        SetStatusText(_static_detail, stats._message.empty() ? "-" : CompactStatus(stats._message));
    }

    void SurfelGIComponentEditor::RefreshReferenceStatus(Render::SurfelGIFeature *feature)
    {
        if (feature == nullptr)
        {
            SetStatusText(_gi_status, "Feature unavailable");
            SetStatusText(_reference_state, "Feature unavailable");
            SetStatusText(_reference_counts, "0 / 0");
            SetStatusText(_reference_time, "-");
            SetStatusText(_reference_range, "-");
            SetStatusText(_reference_errors, "0 / 0");
            SetStatusText(_reference_provenance, "-");
            return;
        }
        feature->PollReferenceFill();
        SetStatusText(_gi_status, "CPU reference fill available");

        const auto &result = feature->ReferenceStats();
        const auto &last_message = feature->ReferenceLastMessage();
        const bool pending = feature->ReferencePending();
        if (pending)
        {
            SetStatusText(_reference_state, std::format("Running request {}", feature->ReferenceRequestId()));
            SetStatusText(_reference_counts, std::format("{} / {} samples", feature->ReferenceCompletedSamples(),
                                                         feature->ReferenceTotalSamples()));
        }
        else if (result._success && feature->ReferenceLastSucceeded())
        {
            const auto requested_mode = feature->ReferenceConfig()._mode;
            const String state = requested_mode == result._settings._mode
                ? std::format("Ready ({})", ReferenceModeName(result._settings._mode))
                : std::format("Ready ({}, requested {})", ReferenceModeName(result._settings._mode),
                              ReferenceModeName(requested_mode));
            SetStatusText(_reference_state, state);
        }
        else if (result._success)
            SetStatusText(_reference_state, "Failed; previous result kept");
        else
            SetStatusText(_reference_state, last_message.empty() ? "Not filled" : CompactStatus(last_message, 54u));
        if (!pending)
            SetStatusText(_reference_counts, std::format("{} / {}", feature->DebugSource().PointCount(), result._total_samples));
        SetStatusText(_reference_time, result._success ? std::format("{:.1f} ms", result._elapsed_milliseconds) : "-");
        SetStatusText(_reference_range, result._success
            ? std::format("{} / {}", FormatVec3(result._minimum_irradiance), FormatVec3(result._maximum_irradiance))
            : "-");
        SetStatusText(_reference_errors, std::format("{} / {}", result._error_count, result._non_finite_count));
        if (result._success)
        {
            const char *profile = result._settings._profile == Render::LightTransport::ECpuIrradianceProfile::kLambertReference
                ? "Lambert Reference" : "Opaque GGX Single Scatter";
            SetStatusText(_reference_provenance,
                std::format("{} / {} / seed {} / point rev {} / scene rev {}",
                            ReferenceModeName(result._settings._mode), profile, result._settings._seed,
                            result._point_revision, result._scene_revision));
        }
        else
        {
            SetStatusText(_reference_provenance, "-");
        }
    }
}
