#include "Inspector/ComponentEditors/LightProbeGroupComponentEditor.h"
#include "UI/ObjectAssetDropdown.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Scene/Components/GIComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/RenderSystem.h"
#include "Render/StaticDiffuseProbeData.h"

#include <algorithm>
#include <cmath>
#include <format>

using namespace Ailu;
using namespace Ailu::UI;

namespace Ailu::Editor
{
    void LightProbeGroupComponentEditor::Build(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::CLightProbeGroup>();
        if (component == nullptr || context._content == nullptr)
            return;
        _edit_session.Begin(context);
        const ComponentEditorContext editor_context = context;

        AddVec3InputRow(context._content, "Probe Count", std::to_string(component->_probe_count.x),
                        std::to_string(component->_probe_count.y), std::to_string(component->_probe_count.z),
                        [this, editor_context](int axis, f32 value)
                        {
                            if (axis < 0 || axis > 2 || !std::isfinite(value))
                                return;
                            const i32 count = std::max(1, static_cast<i32>(std::round(value)));
                            ApplyComponentEdit<ECS::CLightProbeGroup, i32>(
                                _edit_session, editor_context, std::format("probe_count[{}]", axis), "Probe Count", true,
                                [axis](const ECS::CLightProbeGroup &c) -> i32 { return c._probe_count[axis]; },
                                [axis](ECS::CLightProbeGroup &c, const i32 &v) { c._probe_count[axis] = v; },
                                [axis, count](ECS::CLightProbeGroup &c) -> bool
                                {
                                    if (c._probe_count[axis] == count)
                                        return false;
                                    c._probe_count[axis] = count;
                                    return true;
                                });
                        });
        AddVec3InputRow(context._content, "Size", std::format("{:.2f}", component->_size.x),
                        std::format("{:.2f}", component->_size.y), std::format("{:.2f}", component->_size.z),
                        [this, editor_context](int axis, f32 value)
                        {
                            if (axis < 0 || axis > 2 || !std::isfinite(value))
                                return;
                            const f32 next = std::max(0.01f, value);
                            ApplyComponentEdit<ECS::CLightProbeGroup, f32>(
                                _edit_session, editor_context, std::format("size[{}]", axis), "Size", true,
                                [axis](const ECS::CLightProbeGroup &c) -> f32 { return c._size[axis]; },
                                [axis](ECS::CLightProbeGroup &c, const f32 &v) { c._size[axis] = v; },
                                [axis, next](ECS::CLightProbeGroup &c) -> bool
                                {
                                    if (c._size[axis] == next)
                                        return false;
                                    c._size[axis] = next;
                                    return true;
                                });
                        });
        const u32 probe_count = static_cast<u32>(std::max(1, component->_probe_count.x)) *
                                static_cast<u32>(std::max(1, component->_probe_count.y)) *
                                static_cast<u32>(std::max(1, component->_probe_count.z));
        UI::HorizontalBox *count_value_box = nullptr;
        AddPropertyRow(context._content, "Total Probes", &count_value_box);
        count_value_box->AddChild<UI::Text>(std::format("{}", probe_count));
        UI::HorizontalBox *memory_value_box = nullptr;
        AddPropertyRow(context._content, "SH Memory", &memory_value_box);
        memory_value_box->AddChild<UI::Text>(std::format("{} KB", (probe_count * 9u * sizeof(Vector4f)) / 1024u));
        UI::HorizontalBox *status_value_box = nullptr;
        AddPropertyRow(context._content, "Bake Status", &status_value_box);
        _bake_status = status_value_box->AddChild<UI::Text>(component->_baked_data.IsEmpty() ? "Not Baked" : "Baked");
        auto *asset = AddObjectAssetDropdownRow(context._content, "Baked SH",
                                                Render::StaticDiffuseProbeData::StaticType(), component->_baked_data);
        asset->_on_object_asset_selected += [this, editor_context](const Guid &guid, const Ref<Object> &)
        {
            EditComponentMember<ECS::CLightProbeGroup>(_edit_session, editor_context, "baked_data", "Baked SH", false,
                &ECS::CLightProbeGroup::_baked_data, [guid](Guid &field) { field = guid; });
        };
        auto *draw = AddCheckBoxRow(context._content, "Draw Probes", component->_draw_probes);
        draw->_on_click += [this, editor_context](bool enabled)
        {
            EditComponentMember<ECS::CLightProbeGroup>(_edit_session, editor_context, "draw_probes", "Draw Probes", false,
                &ECS::CLightProbeGroup::_draw_probes, [enabled](bool &field) { field = enabled; });
        };
        auto *preview_mode = AddDropdownRow(context._content, "Preview", {"Spherical Harmonics", "Captured Cubemap"});
        preview_mode->SetSelectedIndex(component->_preview_cubemap ? 1 : 0, false);
        preview_mode->_on_selected_changed += [editor_context](i32 index)
        {
            if (auto *group = editor_context.ResolveComponent<ECS::CLightProbeGroup>(); group != nullptr)
                group->_preview_cubemap = index == 1;
        };
        auto *bake = AddButtonRow(context._content, "Bake", "Bake Static SH");
        bake->OnMouseClick() += [editor_context](UIEvent &)
        {
            if (auto *group = editor_context.ResolveComponent<ECS::CLightProbeGroup>(); group != nullptr)
            {
                group->_bake_requested = true;
                editor_context.MarkSceneDirty();
            }
            editor_context.RequestRebuild();
        };
        auto *bake_capture = AddButtonRow(context._content, "Bake + PIX Capture", "Bake and Capture Cubemap Frame with PIX");
        bake_capture->OnMouseClick() += [editor_context](UIEvent &)
        {
            if (auto *group = editor_context.ResolveComponent<ECS::CLightProbeGroup>(); group != nullptr)
            {
                group->_bake_requested = true;
                group->_capture_bake_requested = true;
                editor_context.MarkSceneDirty();
            }
            editor_context.RequestRebuild();
        };
        auto *clear = AddButtonRow(context._content, "Clear Bake", "Clear Static SH");
        clear->OnMouseClick() += [this, editor_context](UIEvent &)
        {
            if (editor_context._is_current && !editor_context._is_current())
                return;
            if (auto *component = editor_context.GetComponent<ECS::CLightProbeGroup>(); component != nullptr)
            {
                if (auto *lighting = editor_context.Registry().GetSystem<ECS::LightingSystem>(); lighting != nullptr)
                    lighting->CancelStaticProbeBake(editor_context._entity);
                if (!component->_baked_data.IsEmpty())
                {
                    EditComponentMember<ECS::CLightProbeGroup>(_edit_session, editor_context, "baked_data", "Clear Bake", false,
                        &ECS::CLightProbeGroup::_baked_data, [](Guid &field) { field = Guid::EmptyGuid(); });
                }
                component->_bake_requested = false;
                component->_capture_bake_requested = false;
                editor_context.MarkSceneDirty();
            }
            editor_context.RequestRebuild();
        };
        _edit_session.BindContent(context._content);
    }

    void LightProbeGroupComponentEditor::Refresh(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::CLightProbeGroup>();
        if (component == nullptr || _bake_status == nullptr)
            return;
        _bake_status->SetText(component->_baked_data.IsEmpty() ? "Not Baked" : "Baked", false);
    }
}
