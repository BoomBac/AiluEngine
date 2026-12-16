#include "Editors/TerrainAssetEditor.h"
#include "UI/ObjectAssetDropdown.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Common/EditorPopup.h"
#include "Common/Selection.h"
#include "Dock/DockManager.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/AssetSystem.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Terrain/TerrainRenderer.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "Scene/Components/TerrainComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Terrain/TerrainQuery.h"
#include "UI/UIFramework.h"
#include "Widgets/RenderView.h"
#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace Ailu::Editor
{
    namespace
    {
        u64 NextTerrainPreviewGeneration()
        {
            static std::atomic<u64> s_next_preview_generation{1u};
            return s_next_preview_generation.fetch_add(1u, std::memory_order_relaxed);
        }

        const Vector<String> kOperationNames{"Set Height", "Raise / Lower", "Flatten", "Smooth", "Noise", "Stamp", "Paint Layer", "Paint By Rule"};

        String TerrainOperationName(ETerrainOperation operation)
        {
            switch (operation)
            {
            case ETerrainOperation::kSetHeight: return "Set Height";
            case ETerrainOperation::kAddHeight: return "Raise / Lower";
            case ETerrainOperation::kFlatten: return "Flatten";
            case ETerrainOperation::kSmooth: return "Smooth";
            case ETerrainOperation::kNoise: return "Noise";
            case ETerrainOperation::kStamp: return "Stamp";
            case ETerrainOperation::kPaintLayer: return "Paint Layer";
            case ETerrainOperation::kPaintByRule: return "Paint By Rule";
            case ETerrainOperation::kCarveSpline: return "Carve Spline";
            case ETerrainOperation::kFlattenSpline: return "Flatten Spline";
            case ETerrainOperation::kGenerateMask: return "Generate Mask";
            }
            return "Unknown Operation";
        }

        String TerrainBrushToolName(ETerrainBrushTool tool)
        {
            switch (tool)
            {
            case ETerrainBrushTool::kSculpt: return "Sculpt";
            case ETerrainBrushTool::kSmooth: return "Smooth";
            case ETerrainBrushTool::kFlatten: return "Flatten";
            case ETerrainBrushTool::kPaint: return "Paint";
            }
            return "Unknown Brush";
        }

        UI::Button *TerrainButton(UI::UIElement *parent, const String &name, const String &label, const std::function<void()> &action)
        {
            auto *button = parent->AddChild<UI::Button>(label);
            button->Name(name);
            ApplyEditorButtonStyle(button);
            button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kAuto, UI::ESizePolicy::kFixed)
                .Size({0.0f, 26.0f}).Margin({2.0f, 2.0f, 2.0f, 2.0f});
            button->OnMouseClick() += [action](UI::UIEvent &event)
            {
                action();
                event._is_handled = true;
            };
            return button;
        }

        UI::HorizontalBox *TerrainActions(UI::UIElement *parent)
        {
            auto *row = parent->AddChild<UI::HorizontalBox>();
            row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            return row;
        }
    }

    TerrainAssetEditor::TerrainAssetEditor() : AssetEditor("Terrain Editor", {340.0f, 740.0f})
    {
        SetPosition({80.0f, 70.0f});
        _operation._region._kind = ETerrainRegion::kCircle;
        _operation._region._center = {64.0f, 64.0f};
        _operation._region._radius = 8.0f;
        _operation._region._falloff = 2.0f;
        _operation._height = 1.0f;
        _operation._rules.emplace_back();
        BuildControls();
    }

    TerrainAssetEditor::~TerrainAssetEditor() { CancelStroke(); }

    void TerrainAssetEditor::Update(f32 dt)
    {
        DockWindow::Update(dt);
        if (!HasAsset())
            return;
        const bool control = Input::IsKeyDown(EKey::kLCONTROL) || Input::IsKeyDown(EKey::kRCONTROL) || Input::IsKeyDown(EKey::kCONTROL);
        if (IsFocus() && control && Input::IsKeyDownAccurate(EKey::kS))
        {
            if (SaveTerrain())
                Report("Saved baked terrain + recipe");
        }
        const auto record = GetAssetRecord();
        SetTitle("Terrain Editor - " + (record ? record->_name : GetAssetGuid().ToString()) + (IsDirty() ? " *" : ""));
        OnUpdate(dt);
    }

    bool TerrainAssetEditor::SaveTerrain()
    {
        if (_stroke_active || _stroke_preview_started || _preview_active)
        {
            Report("Finish or cancel the active Terrain preview before saving");
            return false;
        }
        String error;
        if (_terrain_session.AssetGuid() != GetAssetGuid())
        {
            if (!_terrain_session.Begin(GetAssetGuid(), &error))
            {
                Report(error);
                return false;
            }
        }
        const bool saved = _terrain_session.Save(&error);
        if (!saved)
            Report(error);
        return saved;
    }

    void TerrainAssetEditor::RequestClose()
    {
        CancelStroke();
        if (!IsDirty())
        {
            Close();
            DockWindow::RequestClose();
            return;
        }
        if (!IsEditingAllowed())
        {
            Report(Application::Get()._is_playing_mode ? "Stop Play mode before closing unsaved Terrain changes" :
                "This Terrain asset is read-only; its unsaved candidate cannot be committed");
            return;
        }
        const Weak<TerrainAssetEditor> weak = std::dynamic_pointer_cast<TerrainAssetEditor>(SharedFromThis());
        const Guid expected_guid = GetAssetGuid();
        const ObjectId expected_scene = _context_scene_id;
        const u64 expected_generation = _session_generation;
        const Weak<AssetEditSession> expected_session = GetEditSession();
        EditorPopup::ShowDialogAt(Input::GetMousePos(), "Terrain.Close", "Unsaved Terrain", {320.0f, 130.0f},
            [](UI::VerticalBox *body, UI::Text *)
            {
                auto *text = body->AddChild<EditorText>("Save baked terrain and its operation history before closing?");
                text->SetAutoWrap(true);
                text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            },
            {{"Save", [weak, expected_guid, expected_scene, expected_generation, expected_session]() -> std::optional<String>
                {
                    auto editor = weak.lock();
                    if (!editor)
                        return "Terrain editor no longer exists";
                    editor->CheckSessionBoundary();
                    if (!editor->IsEditingAllowed() || editor->GetAssetGuid() != expected_guid || editor->_context_scene_id != expected_scene ||
                        editor->_session_generation != expected_generation || editor->GetEditSession() != expected_session.lock())
                        return "Terrain editing context changed; changes retained";
                    if (!editor->SaveTerrain())
                        return "Save failed; dirty changes retained";
                    editor->Close();
                    editor->DockWindow::RequestClose();
                    return std::nullopt;
                }},
             {"Discard", [weak, expected_guid, expected_scene, expected_generation, expected_session]() -> std::optional<String>
                {
                    auto editor = weak.lock();
                    if (!editor)
                        return "Terrain editor no longer exists";
                    editor->CheckSessionBoundary();
                    if (!editor->IsEditingAllowed() || editor->GetAssetGuid() != expected_guid || editor->_context_scene_id != expected_scene ||
                        editor->_session_generation != expected_generation || editor->GetEditSession() != expected_session.lock())
                        return "Terrain editing context changed; changes retained";
                    if (!editor->DiscardChanges())
                        return "Discard failed; changes retained";
                    editor->Close();
                    editor->DockWindow::RequestClose();
                    return std::nullopt;
                }, true},
             {"Cancel", []() -> std::optional<String> { return std::nullopt; }}});
    }
    bool TerrainAssetEditor::OnOpen()
    {
        const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain)
            return false;
        _operation._region._center = terrain->GetData()._size * 0.5f;
        _center_inputs[0]->SetContent(std::format("{}", _operation._region._center.x), false);
        _center_inputs[1]->SetContent(std::format("{}", _operation._region._center.y), false);
        _observed_revision = 0u;
        _last_ui_enable_mask = ~0u;
        const auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        _context_scene_id = scene ? scene->ID() : kInvalidObjectId;
        RefreshLayers();
        RefreshHistory();
        RefreshStatus();
        return true;
    }

    void TerrainAssetEditor::OnClose()
    {
        ExitEditMode();
    }

    void TerrainAssetEditor::OnAssetReloaded()
    {
        // A foreign publication invalidates preview; a command's own Commit ends its session before the next input.
        if (_stroke_active || _stroke_preview_started || _preview_active)
            CancelStroke();
        RefreshLayers();
        RefreshHistory();
    }

    void TerrainAssetEditor::OnAssetSaved() { RefreshHistory(); }

    void TerrainAssetEditor::BuildControls()
    {
        auto *surface = _content_root->AddChild<UI::Border>();
        surface->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        ApplyEditorSurface(surface);
        auto *scroll = surface->AddChild<UI::ScrollView>();
        scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        _body = scroll->AddChild<UI::VerticalBox>();
        _body->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        _body->SetPadding({12.0f, 8.0f, 12.0f, 10.0f});
        _body->Name("Terrain.Authoring");
        auto *target_row = TerrainActions(_body);
        _target_info = target_row->AddChild<EditorText>("Select a Terrain instance to edit");
        _target_info->Name("Terrain.Target");
        _target_info->SetAutoWrap(true);
        StyleEditorText(_target_info, true);
        _target_info->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        _edit_mode_button = TerrainButton(target_row, "Terrain.EditMode", "Edit Terrain", [this]()
        {
            if (!_target_entity_guid.IsEmpty())
            {
                ExitEditMode();
                return;
            }
            auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            const auto entity = Selection::FirstEntity();
            if (scene != nullptr && scene->IsValidEntity(entity) && !GetAssetGuid().IsEmpty())
                EnterEditMode(*scene, entity);
            else
                Report("Select a Terrain instance using this asset, then choose Edit Terrain in its Inspector");
        });
        auto *actions = TerrainActions(_body);
        TerrainButton(actions, "Terrain.Save", "Save Terrain", [this]()
        {
            if (SaveTerrain())
                Report("Saved baked terrain + recipe");
        });
        TerrainButton(actions, "Terrain.Undo", "Undo", [this]() { CancelStroke(); Report(EditorCommandManager::Get().Undo()._message); });
        TerrainButton(actions, "Terrain.Redo", "Redo", [this]() { CancelStroke(); Report(EditorCommandManager::Get().Redo()._message); });
        TerrainButton(actions, "Terrain.Cancel", "Cancel Preview", [this]() { CancelStroke(); Report("Preview cancelled"); });
        _status = _body->AddChild<EditorText>();
        _status->Name("Terrain.Status");
        _status->SetAutoWrap(true);
        StyleEditorText(_status, true);
        _status->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin({0, 4, 0, 8});

        auto *mode_row = TerrainActions(_body);
        const std::array<String, 4> mode_names{"Sculpt", "Paint", "Generate", "Settings"};
        for (u32 index = 0u; index < mode_names.size(); ++index)
        {
            _mode_tabs[index] = TerrainButton(mode_row, "Terrain.Mode." + mode_names[index], mode_names[index],
                [this, index]() { SetPanelMode(static_cast<EPanelMode>(index)); });
        }
        const auto make_panel = [this](const String &name)
        {
            auto *panel = _body->AddChild<UI::VerticalBox>();
            panel->Name("Terrain.Panel." + name);
            panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            return panel;
        };
        _brush_panel = make_panel("Sculpt");
        _paint_panel = make_panel("Paint");
        _generate_panel = make_panel("Generate");
        _settings_panel = make_panel("Settings");
        AddSectionTitle(_brush_panel, "Brush");
        auto *tool = AddDropdownRow(_generate_panel, "Operation", kOperationNames);
        tool->Name("Terrain.Operation");
        tool->SetSelectedIndex(static_cast<i32>(_operation._kind), false);
        tool->_on_selected_changed += [this](i32 index)
        {
            if (index >= 0 && index < static_cast<i32>(kOperationNames.size()))
                _operation._kind = static_cast<ETerrainOperation>(index);
            SetPanelMode(EPanelMode::kGenerate);
        };
        _brush_tool = AddDropdownRow(_brush_panel, "Brush tool", {"Sculpt", "Smooth", "Flatten", "Paint"});
        _brush_tool->Name("Terrain.BrushTool");
        _brush_tool->SetSelectedIndex(static_cast<i32>(_brush_settings._tool), false);
        _brush_tool->_on_selected_changed += [this](i32 index)
        {
            if (index >= 0 && index <= static_cast<i32>(ETerrainBrushTool::kPaint))
            {
                _brush_settings._tool = static_cast<ETerrainBrushTool>(index);
                SetPanelMode(index == static_cast<i32>(ETerrainBrushTool::kPaint) ? EPanelMode::kPaint : EPanelMode::kSculpt);
            }
            RefreshStatus();
        };
        auto *brush_profile = AddDropdownRow(_brush_panel, "Brush profile", {"Soft", "Hard", "Sphere", "Tip"});
        brush_profile->Name("Terrain.BrushProfile");
        brush_profile->SetSelectedIndex(static_cast<i32>(_brush_settings._profile), false);
        brush_profile->_on_selected_changed += [this](i32 index)
        {
            if (index >= 0 && index <= static_cast<i32>(ETerrainBrushProfile::kTip))
                _brush_settings._profile = static_cast<ETerrainBrushProfile>(index);
            RefreshStatus();
        };
        _brush_size_slider = AddFloatSliderRow(_brush_panel, "Brush size (m)", 4.0f, 128.0f, 16.0f,
            [this](f32 value) { _brush_settings._radius = value * 0.5f; });
        _brush_size_slider->Name("Terrain.BrushSize");
        _brush_strength_slider = AddFloatSliderRow(_brush_panel, "Brush strength", 0.0f, 1.0f, 0.35f,
            [this](f32 value) { _brush_settings._strength = value; });
        _brush_strength_slider->Name("Terrain.BrushStrength");
        AddFloatSliderRow(_brush_panel, "Hardness", 0.0f, 0.99f, 0.2f,
            [this](f32 value) { _brush_settings._hardness = value; })->Name("Terrain.BrushHardness");
        AddFloatInputRow(_brush_panel, "Sculpt rate (m/s)", "2", [this](f32 value) { _brush_settings._height_rate = value; })
            ->Name("Terrain.BrushHeightRate");
        AddFloatInputRow(_brush_panel, "Response rate (1/s)", "6", [this](f32 value) { _brush_settings._response_rate = value; })
            ->Name("Terrain.BrushResponseRate");
        AddFloatInputRow(_brush_panel, "Smooth radius (m)", "2", [this](f32 value) { _brush_settings._smooth_radius = value; })
            ->Name("Terrain.BrushSmoothRadius");
        _fixed_flatten = AddCheckBoxRow(_brush_panel, "Fixed Flatten Height", false);
        _fixed_flatten->Name("Terrain.BrushFlattenFixed");
        _fixed_flatten->_on_click += [this](bool value) { _flatten_height_fixed = value; RefreshStatus(); };
        _flatten_height_input = AddFloatInputRow(_brush_panel, "Flatten target (m)", "0", [this](f32 value)
            { _brush_settings._target_height = value; });
        _flatten_height_input->Name("Terrain.BrushFlattenTarget");
        TerrainButton(_brush_panel, "Terrain.PickFlattenHeight", "Pick height", [this]() { PickHeightFromCursor(); });
        TerrainButton(_paint_panel, "Terrain.PickPaintLayer", "Pick dominant layer", [this]() { PickLayerFromCursor(); });
        AddSectionTitle(_paint_panel, "Target layers");
        _paint_layer_dropdown = AddDropdownRow(_paint_panel, "Paint layer", {});
        _paint_layer_dropdown->Name("Terrain.PaintLayer");
        _paint_layer_dropdown->_on_selected_changed += [this](i32 index)
        {
            const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
            if (terrain && index >= 0 && index < static_cast<i32>(terrain->GetData()._layers.size()))
            {
                _layer = terrain->GetData()._layers[index]._guid;
                RefreshLayers();
                RefreshStatus();
            }
        };
        _paint_hint = _paint_panel->AddChild<EditorText>();
        _paint_hint->Name("Terrain.PaintHint");
        _paint_hint->SetAutoWrap(true);
        StyleEditorText(_paint_hint, true);
        AddSectionTitle(_generate_panel, "Generate");
        auto *region = AddDropdownRow(_generate_panel, "Region", {"All", "Rectangle", "Circle", "Polygon"});
        region->Name("Terrain.Region");
        region->SetSelectedIndex(static_cast<i32>(_operation._region._kind), false);
        region->_on_selected_changed += [this](i32 index) { _operation._region._kind = static_cast<ETerrainRegion>(index); };
        _center_inputs[0] = AddFloatInputRow(_generate_panel, "Center X (m)", "64", [this](f32 value) { _operation._region._center.x = value; });
        _center_inputs[0]->Name("Terrain.CenterX");
        _center_inputs[1] = AddFloatInputRow(_generate_panel, "Center Z (m)", "64", [this](f32 value) { _operation._region._center.y = value; });
        _center_inputs[1]->Name("Terrain.CenterZ");
        AddFloatInputRow(_generate_panel, "Radius (m)", "8", [this](f32 value) { _operation._region._radius = value; })->Name("Terrain.Radius");
        AddFloatInputRow(_generate_panel, "Width (m)", "10", [this](f32 value) { _operation._region._size.x = value; });
        AddFloatInputRow(_generate_panel, "Depth (m)", "10", [this](f32 value) { _operation._region._size.y = value; });
        AddFloatInputRow(_generate_panel, "Rotation (deg)", "0", [this](f32 value) { _operation._region._rotation_degrees = value; });
        AddFloatInputRow(_generate_panel, "Falloff (m)", "2", [this](f32 value) { _operation._region._falloff = value; })->Name("Terrain.Falloff");
        AddFloatSliderRow(_generate_panel, "Strength", 0.0f, 1.0f, 1.0f, [this](f32 value) { _operation._strength = value; })->Name("Terrain.Strength");
        AddFloatInputRow(_generate_panel, "Height / Delta (m)", "1", [this](f32 value) { _operation._height = value; })->Name("Terrain.Height");
        AddFloatInputRow(_generate_panel, "Smooth radius (m)", "2", [this](f32 value) { _operation._smooth_radius = value; });
        AddTextInputRow(_generate_panel, "Polygon x,z;...", "", [this](const String &text)
        {
            Vector<Vector2f> vertices;
            std::istringstream stream(text);
            String vertex;
            while (std::getline(stream, vertex, ';') && vertices.size() <= 64u)
            {
                std::replace(vertex.begin(), vertex.end(), ',', ' ');
                std::istringstream point(vertex);
                Vector2f value;
                if (!(point >> value.x >> value.y))
                {
                    Report("Invalid polygon: use x,z;x,z;...");
                    return;
                }
                vertices.push_back(value);
            }
            _operation._region._vertices = std::move(vertices);
        });
        auto *apply_row = TerrainActions(_generate_panel);
        TerrainButton(apply_row, "Terrain.Apply", "Apply Parameters", [this]() { ApplyParameters(); });

        auto *noise_section = _generate_panel->AddChild<UI::CollapsibleView>("Noise / Stamp");
        noise_section->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *noise = noise_section->GetContent()->AddChild<UI::VerticalBox>();
        AddFloatInputRow(noise, "Amplitude (m)", "1", [this](f32 value) { _operation._amplitude = value; });
        AddFloatInputRow(noise, "Wavelength (m)", "32", [this](f32 value) { _operation._wavelength = value; });
        AddTextInputRow(noise, "Seed", "0", [this](const String &text)
        {
            u32 value = 0u;
            const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
            if (parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size())
                _operation._seed = value;
        });
        auto *stamp = AddObjectAssetDropdownRow(noise, "Stamp source", TerrainAsset::StaticType());
        stamp->Name("Terrain.StampSource");
        stamp->_on_object_asset_selected += [this](const Guid &guid, const Ref<Object> &) { _stamp_source = guid; };
        AddFloatInputRow(noise, "Stamp width (m)", "10", [this](f32 value) { _operation._stamp._size.x = value; });
        AddFloatInputRow(noise, "Stamp depth (m)", "10", [this](f32 value) { _operation._stamp._size.y = value; });
        AddFloatInputRow(noise, "Stamp scale", "1", [this](f32 value) { _operation._stamp._height_scale = value; });
        AddFloatInputRow(noise, "Stamp offset (m)", "0", [this](f32 value) { _operation._stamp._height_offset = value; });
        auto *stamp_blend = AddDropdownRow(noise, "Stamp blend", {"Add", "Replace"});
        stamp_blend->SetSelectedIndex(1, false);
        stamp_blend->_on_selected_changed += [this](i32 value) { _operation._stamp._blend = static_cast<ETerrainStampBlend>(value); };

        AddSectionTitle(_settings_panel, "Material layers");
        _layers = AddDropdownRow(_settings_panel, "Configure layer", {});
        _layers->Name("Terrain.Layer");
        _layers->_on_selected_changed += [this](i32 index)
        {
            const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
            if (terrain && index >= 0 && index < static_cast<i32>(terrain->GetData()._layers.size()))
            {
                _layer = terrain->GetData()._layers[index]._guid;
                RefreshLayers();
            }
        };
        for (u32 channel = 0u; channel < 3u; ++channel)
        {
            const char *labels[] = {"Albedo", "Normal", "Mask"};
            auto *texture = AddObjectAssetDropdownRow(_settings_panel, labels[channel], Render::Texture2D::StaticType());
            _layer_textures[channel] = texture;
            texture->Name(String("Terrain.LayerTexture.") + labels[channel]);
            texture->_on_object_asset_selected += [this, channel](const Guid &guid, const Ref<Object> &)
            {
                const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
                if (!terrain || !IsEditingAllowed())
                    return;
                auto data = terrain->GetData();
                for (auto &layer : data._layers)
                {
                    if (layer._guid != _layer)
                        continue;
                    TerrainLayer configuration = _layer_config_dirty && _pending_layer_config._guid == layer._guid
                        ? _pending_layer_config : layer;
                    Guid *config_channels[] = {&configuration._albedo, &configuration._normal, &configuration._mask};
                    *config_channels[channel] = guid;
                    CommitLayerConfiguration(std::move(configuration));
                    return;
                }
            };
        }
        _layer_name_input = AddTextInputRow(_settings_panel, "Layer name", "", [this](const String &value)
        {
            _pending_layer_config._name = value;
            _layer_config_dirty = true;
        });
        _layer_name_input->Name("Terrain.LayerName");
        _layer_config_inputs[0] = AddFloatInputRow(_settings_panel, "Tile size (m)", "4", [this](f32 value)
        {
            _pending_layer_config._tile_size = value;
            _layer_config_dirty = true;
        });
        _layer_config_inputs[0]->Name("Terrain.LayerTileSize");
        _layer_config_inputs[1] = AddFloatInputRow(_settings_panel, "Roughness", "0.8", [this](f32 value)
        {
            _pending_layer_config._roughness = value;
            _layer_config_dirty = true;
        });
        _layer_config_inputs[1]->Name("Terrain.LayerRoughness");
        _layer_config_inputs[2] = AddFloatInputRow(_settings_panel, "Normal strength", "1", [this](f32 value)
        {
            _pending_layer_config._normal_strength = value;
            _layer_config_dirty = true;
        });
        _layer_config_inputs[2]->Name("Terrain.LayerNormalStrength");
        TerrainButton(_settings_panel, "Terrain.LayerApply", "Apply Layer Changes", [this]() { ApplyPendingLayerConfiguration(); });
        auto *base_help = _settings_panel->AddChild<EditorText>(
            "Texture selection and Apply Layer Changes create one Undo. Click Save Terrain to write changes to the asset file.");
        base_help->SetAutoWrap(true);
        auto *material_actions = TerrainActions(_settings_panel);
        auto *add_layer = TerrainButton(material_actions, "Terrain.AddLayer", "Add Layer", [this]() { AddLayer(); });
        add_layer->SetStyleId("Editor.ToolbarButtonOutlined");
        _weights = _settings_panel->AddChild<EditorText>();
        _weights->Name("Terrain.WeightPreview");
        _weights->SetAutoWrap(true);
        StyleEditorText(_weights, true);
        auto *rules = _generate_panel->AddChild<UI::CollapsibleView>("Material Rule (later operations override)");
        rules->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *rule_body = rules->GetContent()->AddChild<UI::VerticalBox>();
        AddFloatInputRow(rule_body, "Min height (m)", "-10000", [this](f32 value) { _operation._rules[0]._min_height = value; });
        AddFloatInputRow(rule_body, "Max height (m)", "10000", [this](f32 value) { _operation._rules[0]._max_height = value; });
        AddFloatInputRow(rule_body, "Height feather (m)", "0", [this](f32 value) { _operation._rules[0]._height_feather = value; });
        AddFloatInputRow(rule_body, "Min slope (deg)", "0", [this](f32 value) { _operation._rules[0]._min_slope = value; });
        AddFloatInputRow(rule_body, "Max slope (deg)", "90", [this](f32 value) { _operation._rules[0]._max_slope = value; });
        AddFloatInputRow(rule_body, "Slope feather (deg)", "0", [this](f32 value) { _operation._rules[0]._slope_feather = value; });
        AddCheckBoxRow(rule_body, "Reset to base", false)->_on_click += [this](bool value) { _operation._reset_to_base = value; };

        AddSectionTitle(_settings_panel, "Recipe history");
        _history = AddDropdownRow(_settings_panel, "Record", {});
        _history->Name("Terrain.History");
        _history->_on_selected_changed += [this](i32 index)
        {
            _selected_history = index;
            if (_history_recipe._base && index >= 0 && index < static_cast<i32>(_history_recipe._records.size()) && _history_recipe._records[index])
                _history_enabled->SetChecked(_history_recipe._records[index]->_enabled, false);
            RefreshStatus();
        };
        _history_enabled = AddCheckBoxRow(_settings_panel, "Enabled", true);
        _history_enabled->Name("Terrain.HistoryEnabled");
        _history_enabled->_on_click += [this](bool enabled)
        {
            if (_history_recipe._base && _selected_history >= 0 && _selected_history < static_cast<i32>(_history_recipe._records.size()) &&
                _history_recipe._records[_selected_history])
            {
                auto record = std::make_shared<TerrainRecipeRecord>(*_history_recipe._records[_selected_history]);
                record->_enabled = enabled;
                _history_recipe._records[_selected_history] = std::move(record);
                _history_recipe._baked_content_hash = 0u;
            }
        };
        _history_info = _settings_panel->AddChild<EditorText>();
        _history_info->SetAutoWrap(true);
        _history_info->Name("Terrain.HistoryInfo");
        StyleEditorText(_history_info, true);
        auto *history_actions = TerrainActions(_settings_panel);
        TerrainButton(history_actions, "Terrain.HistoryUpdate", "Use Parameters", [this]()
        {
            if (!_history_recipe._base || _selected_history < 0 || _selected_history >= static_cast<i32>(_history_recipe._records.size()) ||
                !_history_recipe._records[_selected_history] ||
                _history_recipe._records[_selected_history]->_kind != TerrainRecipeRecord::EKind::kOperations ||
                _history_recipe._records[_selected_history]->_operations.size() != 1u)
            {
                Report("Use Parameters edits a single-operation record; stroke dabs remain grouped.");
                return;
            }
            auto record = std::make_shared<TerrainRecipeRecord>(*_history_recipe._records[_selected_history]);
            auto &previous = record->_operations[0];
            auto replacement = MakeOperation(_operation._region._center, false);
            replacement._id = previous._id;
            replacement._enabled = previous._enabled;
            previous = std::move(replacement);
            _history_recipe._records[_selected_history] = std::move(record);
            _history_recipe._baked_content_hash = 0u;
            Report("Parameters staged. Preview Replay then Commit.");
        });
        TerrainButton(history_actions, "Terrain.HistoryEarlier", "Earlier", [this]()
        {
            if (_selected_history > 0)
            {
                std::swap(_history_recipe._records[_selected_history], _history_recipe._records[_selected_history - 1]);
                _history_recipe._baked_content_hash = 0u;
                --_selected_history;
                Report("Order staged. Preview Replay then Commit.");
            }
        });
        TerrainButton(history_actions, "Terrain.HistoryCheckpoint", "Checkpoint", [this]()
        {
            const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
            if (terrain && terrain->GetRecipe() && !terrain->GetRecipe()->_records.empty())
                ResetBase(terrain->GetData());
        });
        auto *replay_actions = TerrainActions(_settings_panel);
        TerrainButton(replay_actions, "Terrain.ReplayPreview", "Preview Replay", [this]() { PreviewHistory(); });
        TerrainButton(replay_actions, "Terrain.CommitPreview", "Commit Preview", [this]() { CommitPreview(); });

        auto *import_section = _settings_panel->AddChild<UI::CollapsibleView>("Import / Reset Base");
        import_section->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        import_section->SetCollapsed(true);
        auto *import_body = import_section->GetContent()->AddChild<UI::VerticalBox>();
        AddTextInputRow(import_body, "Raw project URI", "", [this](const String &value) { _import_uri = value; })->Name("Terrain.ImportUri");
        AddDropdownRow(import_body, "Encoding", {"R16 UNorm", "Float32 LE"})->_on_selected_changed += [this](i32 index) { _import_encoding = index; };
        auto *import_actions = TerrainActions(import_body);
        TerrainButton(import_actions, "Terrain.ImportRaw", "Import Raw", [this]() { ImportRaw(); });
        TerrainButton(import_actions, "Terrain.ResetBase", "Reset Recipe to Current", [this]()
        {
            if (const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid()))
                ResetBase(terrain->GetData());
        });
        ApplyEditorPropertyStyles(_body);
        RefreshPanelMode();
    }

    bool TerrainAssetEditor::IsEditingAllowed() const
    {
        if (!HasAsset() || Application::Get()._is_playing_mode)
            return false;
        const auto record = AssetSystem::Get().Database().Find(GetAssetGuid());
        return record.has_value() && !AssetSystem::Get().Storage().IsReadOnly(record->_domain);
    }

    void TerrainAssetEditor::SetPanelMode(EPanelMode mode)
    {
        if (_stroke_active)
            CancelStroke();
        _panel_mode = mode;
        if (_brush_tool != nullptr)
        {
            if (mode == EPanelMode::kPaint)
                _brush_settings._tool = ETerrainBrushTool::kPaint;
            else if (mode == EPanelMode::kSculpt && _brush_settings._tool == ETerrainBrushTool::kPaint)
                _brush_settings._tool = ETerrainBrushTool::kSculpt;
            _brush_tool->SetSelectedIndex(static_cast<i32>(_brush_settings._tool), false);
        }
        const bool brush_panel_active = mode == EPanelMode::kSculpt || mode == EPanelMode::kPaint;
        _brush_enabled = brush_panel_active && !_target_entity_guid.IsEmpty() && IsEditingAllowed();
        if (_brush_enabled)
        {
            auto *view = dynamic_cast<SceneView *>(DockManager::Get().FindDockWindow("Ailu::Editor::SceneView"));
            if (view != nullptr)
                view->SetTerrainEditor(std::dynamic_pointer_cast<TerrainAssetEditor>(SharedFromThis()));
            else
            {
                _brush_enabled = false;
                Report("Open SceneView, select a Terrain instance, then choose Edit Terrain in its Inspector");
            }
        }
        else if (brush_panel_active && _target_entity_guid.IsEmpty())
            Report("Select a Terrain instance using this asset, then choose Edit Terrain in its Inspector");
        RefreshPanelMode();
        UpdateTargetHeader();
        RefreshStatus();
    }

    void TerrainAssetEditor::RefreshPanelMode()
    {
        if (_brush_panel != nullptr)
            _brush_panel->SetVisibility(_panel_mode == EPanelMode::kSculpt || _panel_mode == EPanelMode::kPaint
                ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
        if (_paint_panel != nullptr)
            _paint_panel->SetVisibility(_panel_mode == EPanelMode::kPaint ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
        if (_generate_panel != nullptr)
            _generate_panel->SetVisibility(_panel_mode == EPanelMode::kGenerate ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
        if (_settings_panel != nullptr)
            _settings_panel->SetVisibility(_panel_mode == EPanelMode::kSettings ? UI::EVisibility::kVisible : UI::EVisibility::kCollapsed);
        for (u32 index = 0u; index < 4u; ++index)
            if (_mode_tabs[index] != nullptr)
                _mode_tabs[index]->SetStyleId(index == static_cast<u32>(_panel_mode) ? "Primary" : "Editor.ToolbarButton");
        if (_edit_mode_button != nullptr)
        {
            _edit_mode_button->SetText(_target_entity_guid.IsEmpty() ? "Edit Terrain" : "Exit");
            _edit_mode_button->SetInteractiveEnabled(IsEditingAllowed() && !_stroke_active);
        }
    }

    void TerrainAssetEditor::UpdateTargetHeader()
    {
        if (_target_info == nullptr)
            return;
        const auto record = GetAssetRecord();
        const String asset_name = record ? record->_name : String("Terrain");
        if (_target_entity_guid.IsEmpty())
        {
            _target_info->SetText(std::format("{}\nSelect a Terrain instance to edit", asset_name), false);
            return;
        }
        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (scene == nullptr || scene->ID() != _target_scene_id)
        {
            _target_info->SetText(std::format("{}\nTarget scene is no longer active", asset_name), false);
            return;
        }
        const auto entity = scene->FindEntity(_target_entity_guid);
        const auto *component = scene->IsValidEntity(entity) ? scene->GetRegister().GetComponent<ECS::TerrainComponent>(entity) : nullptr;
        const auto terrain = component ? component->_terrain.Resolve() : nullptr;
        if (!terrain || component->_terrain.GetGuid() != GetAssetGuid())
        {
            _target_info->SetText(std::format("{}\nTarget instance is no longer valid", asset_name), false);
            return;
        }
        u32 shared_instances = 0u;
        for (const auto &instance : scene->GetRegister().View<ECS::TerrainComponent>())
            shared_instances += instance._terrain.GetGuid() == GetAssetGuid();
        const auto &data = terrain->GetData();
        const String access = record && !AssetSystem::Get().Storage().IsReadOnly(record->_domain) ? "Writable" : "Read-only";
        _target_info->SetText(std::format("{}\n{:.0f} x {:.0f} m | {}² height | {} instances | {}",
            asset_name, data._size.x, data._size.y, data._height_resolution.x, shared_instances, access), false);
    }

    bool TerrainAssetEditor::EnterEditMode(SceneManagement::Scene &scene, ECS::Entity entity)
    {
        if (!IsEditingAllowed() || SceneManagement::SceneMgr::Get().ActiveScene() != &scene || !scene.IsValidEntity(entity))
        {
            Report("Terrain edit mode requires a valid instance in the active Edit scene");
            return false;
        }
        const auto *component = scene.GetRegister().GetComponent<ECS::TerrainComponent>(entity);
        if (component == nullptr || component->_terrain.GetGuid() != GetAssetGuid() || !component->_visible || !scene.IsEntityEnabled(entity) ||
            !scene.GetRegister().IsComponentEnabled<ECS::TerrainComponent>(entity))
        {
            Report("The selected instance is not a visible, enabled Terrain using this asset");
            return false;
        }
        if (_stroke_active)
            CancelStroke();
        _target_scene_id = scene.ID();
        _target_entity_guid = scene.GetEntityGuid(entity);
        _context_scene_id = scene.ID();
        auto *view = dynamic_cast<SceneView *>(DockManager::Get().FindDockWindow("Ailu::Editor::SceneView"));
        if (view == nullptr)
        {
            _target_scene_id = kInvalidObjectId;
            _target_entity_guid = Guid::EmptyGuid();
            _brush_enabled = false;
            Report("Open SceneView before entering Terrain edit mode");
            UpdateTargetHeader();
            return false;
        }
        view->SetTerrainEditor(std::dynamic_pointer_cast<TerrainAssetEditor>(SharedFromThis()));
        view->SetFocus(true);
        _brush_enabled = _panel_mode == EPanelMode::kSculpt || _panel_mode == EPanelMode::kPaint;
        RefreshPanelMode();
        Report(std::format("Editing {}. LMB paints the locked instance; Shift reverses Sculpt or paints the base layer; Esc cancels/exits.",
            GetAssetRecord() ? GetAssetRecord()->_name : String("Terrain")));
        UpdateTargetHeader();
        return true;
    }

    void TerrainAssetEditor::ExitEditMode()
    {
        if (auto *view = dynamic_cast<SceneView *>(DockManager::Get().FindDockWindow("Ailu::Editor::SceneView"));
            view != nullptr && view->IsTerrainEditorBound(this))
        {
            view->SetTerrainEditor(nullptr);
            return;
        }
        DeactivateEditModeFromView();
    }

    void TerrainAssetEditor::DeactivateEditModeFromView()
    {
        CancelStroke();
        _brush_enabled = false;
        _target_scene_id = kInvalidObjectId;
        _target_entity_guid = Guid::EmptyGuid();
        UpdateTargetHeader();
        RefreshPanelMode();
        RefreshStatus();
    }

    ECS::Entity TerrainAssetEditor::ResolveEditTarget(const SceneManagement::Scene &scene) const
    {
        return !_target_entity_guid.IsEmpty() && scene.ID() == _target_scene_id ? scene.FindEntity(_target_entity_guid) : ECS::kInvalidEntity;
    }

    bool TerrainAssetEditor::IsEditTarget(const SceneManagement::Scene &scene, ECS::Entity entity) const
    {
        return !_target_entity_guid.IsEmpty() && scene.ID() == _target_scene_id && scene.IsValidEntity(entity) &&
            scene.GetEntityGuid(entity) == _target_entity_guid;
    }

    void TerrainAssetEditor::AdjustBrushSize(bool increase)
    {
        if (!_brush_enabled || _stroke_active || _brush_size_slider == nullptr)
            return;
        const f32 diameter = std::clamp(_brush_settings._radius * 2.0f * (increase ? 1.15f : 1.0f / 1.15f), 4.0f, 128.0f);
        _brush_size_slider->SetValue(diameter);
    }

    void TerrainAssetEditor::AdjustBrushStrength(bool increase)
    {
        if (!_brush_enabled || _stroke_active || _brush_strength_slider == nullptr)
            return;
        _brush_strength_slider->SetValue(std::clamp(_brush_settings._strength + (increase ? 0.05f : -0.05f), 0.0f, 1.0f));
    }

    void TerrainAssetEditor::BeginTemporarySmooth()
    {
        if (!_brush_enabled || _stroke_active || _panel_mode != EPanelMode::kSculpt || _temporary_smooth)
            return;
        _temporary_smooth = true;
        _saved_brush_tool = _brush_settings._tool;
        _brush_settings._tool = ETerrainBrushTool::kSmooth;
        if (_brush_tool != nullptr)
            _brush_tool->SetSelectedIndex(static_cast<i32>(_brush_settings._tool), false);
        RefreshStatus();
    }

    void TerrainAssetEditor::EndTemporarySmooth()
    {
        if (!_temporary_smooth)
            return;
        _temporary_smooth = false;
        if (!_stroke_active)
        {
            _brush_settings._tool = _saved_brush_tool;
            if (_brush_tool != nullptr)
                _brush_tool->SetSelectedIndex(static_cast<i32>(_brush_settings._tool), false);
            RefreshStatus();
        }
    }

    bool TerrainAssetEditor::PickHeightFromCursor()
    {
        auto *view = dynamic_cast<SceneView *>(DockManager::Get().FindDockWindow("Ailu::Editor::SceneView"));
        TerrainSample sample;
        if (!view || !view->TryGetTerrainHoverSample(sample))
        {
            Report("Move the pointer over the target Terrain to pick a height");
            return false;
        }
        _brush_settings._target_height = sample._position.y;
        _flatten_height_fixed = true;
        if (_fixed_flatten != nullptr)
            _fixed_flatten->SetChecked(true, false);
        if (_flatten_height_input != nullptr)
            _flatten_height_input->SetContent(std::format("{:.3f}", _brush_settings._target_height), false);
        Report(std::format("Flatten target set to {:.3f} m", _brush_settings._target_height));
        return true;
    }

    bool TerrainAssetEditor::PickLayerFromCursor()
    {
        auto *view = dynamic_cast<SceneView *>(DockManager::Get().FindDockWindow("Ailu::Editor::SceneView"));
        TerrainSample sample;
        if (!view || !view->TryGetTerrainHoverSample(sample))
        {
            Report("Move the pointer over the target Terrain to pick a layer");
            return false;
        }
        const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain || terrain->GetData()._layers.empty())
            return false;
        const u32 layer_count = static_cast<u32>(terrain->GetData()._layers.size());
        const u32 dominant = static_cast<u32>(std::distance(sample._weights.begin(),
            std::max_element(sample._weights.begin(), sample._weights.begin() + layer_count)));
        _layer = terrain->GetData()._layers[dominant]._guid;
        RefreshLayers();
        SetPanelMode(EPanelMode::kPaint);
        Report(std::format("Paint layer selected: {}", terrain->GetData()._layers[dominant]._name));
        return true;
    }

    bool TerrainAssetEditor::TryGetWorkingTerrain(const Guid &guid, u64 base_revision, const TerrainData *&data) const
    {
        if ((!_stroke_active && !_stroke_preview_started) || !_terrain_session.IsActive() || _stroke_asset_guid != guid ||
            _stroke_base_revision != base_revision)
            return false;
        data = &_terrain_session.Working();
        return true;
    }

    bool TerrainAssetEditor::ApplyBrushSamples(std::span<const TerrainStrokeSample> samples)
    {
        if (samples.empty())
            return true;
        String error;
        if (!_terrain_session.ApplyBrushStrokeSamples(samples, &error))
        {
            CancelStroke();
            Report(error.empty() ? "Terrain stroke batch failed; the entire private stroke was cancelled" : error);
            return false;
        }
        TerrainRenderUpdate update;
        if (!_terrain_session.CollectPreviewUpdate(_stroke_scene_id, _stroke_generation, update, &error))
        {
            if (!error.empty())
            {
                CancelStroke();
                Report(error);
                return false;
            }
            return true;
        }
        if (update._asset_guid.IsEmpty())
            return true;
        auto *pipeline = Render::RenderPipeline::Instance();
        auto *renderer = pipeline && pipeline->GetRenderer()
            ? dynamic_cast<Render::TerrainRenderer *>(pipeline->GetRenderer()->FindFeature("Terrain")) : nullptr;
        if (!renderer || !renderer->QueuePreviewUpdate(update))
        {
            CancelStroke();
            Report("Terrain preview packet could not be queued; the entire private stroke was cancelled");
            return false;
        }
        if (!_terrain_session.AcknowledgePreviewUpdate(update._sequence))
        {
            CancelStroke();
            Report("Terrain preview packet acknowledgement did not match the active stroke");
            return false;
        }
        _stroke_preview_sequence = update._sequence;
        _stroke_preview_started = true;
        RefreshStatus();
        return true;
    }

    void TerrainAssetEditor::Report(String message)
    {
        _message = std::move(message);
        RefreshStatus();
    }

    void TerrainAssetEditor::CompleteStrokePreview(bool promote)
    {
        if (!_stroke_preview_started)
            return;
        auto *pipeline = Render::RenderPipeline::Instance();
        auto *renderer = pipeline && pipeline->GetRenderer()
            ? dynamic_cast<Render::TerrainRenderer *>(pipeline->GetRenderer()->FindFeature("Terrain")) : nullptr;
        if (renderer)
        {
            TerrainRenderUpdate terminal;
            terminal._asset_guid = _stroke_asset_guid;
            terminal._scene_identity = _stroke_scene_id;
            terminal._base_revision = _stroke_base_revision;
            terminal._session_generation = _stroke_generation;
            terminal._from_sequence = terminal._sequence = _stroke_preview_sequence;
            terminal._signal = promote ? ETerrainPreviewSignal::kPromote : ETerrainPreviewSignal::kCancel;
            if (promote)
            {
                const auto published = AssetSystem::Get().LoadSnapshot<TerrainAsset>(_stroke_asset_guid);
                const auto change_set = published ? published->GetPublishedChangeSet() : nullptr;
                if (published && change_set && change_set->_from_snapshot_revision == _stroke_base_revision &&
                    change_set->_to_snapshot_revision == AssetSystem::Get().GetHandle<TerrainAsset>(_stroke_asset_guid).GetRevision())
                {
                    terminal._published_revision = change_set->_to_snapshot_revision;
                    terminal._target_content_hash = change_set->_target_content_hash;
                }
                else
                    promote = false;
            }
            if (!promote)
                terminal._signal = ETerrainPreviewSignal::kCancel;
            renderer->TerminatePreview(std::move(terminal)); // A rejected promote falls back to the authoritative full/delta asset path.
        }
        _stroke_preview_started = false;
        _stroke_preview_sequence = 0u;
    }

    void TerrainAssetEditor::CommitSession(const String &success_message, bool stroke)
    {
        const auto result = stroke ? _terrain_session.CommitStroke() : _terrain_session.Commit();
        if (result._success)
        {
            if (stroke)
            {
                _stroke_active = false;
                CompleteStrokePreview(true);
            }
            _observed_revision = AssetSystem::Get().GetHandle<TerrainAsset>(GetAssetGuid()).GetRevision();
            const bool informative = result._message.find("older undo command") != String::npos ||
                result._message.find("without Undo") != String::npos || result._message == "no_change";
            if (!stroke)
                RefreshLayers();
            RefreshHistory();
            Report(informative ? result._message : success_message);
            return;
        }
        if (result._error_code != "terrain_history_budget")
        {
            if (stroke)
                CancelStroke();
            Report(result._message);
            return;
        }
        if (stroke)
        {
            CancelStroke();
            Report("Terrain stroke exceeds the shared Undo budget; no changes from this stroke were published");
            return;
        }
        if (_pending_non_undo_confirmation)
            return;
        _pending_non_undo_confirmation = true;
        const auto weak = Weak<TerrainAssetEditor>(std::dynamic_pointer_cast<TerrainAssetEditor>(SharedFromThis()));
        const Guid expected_guid = GetAssetGuid();
        const ObjectId expected_scene = _context_scene_id;
        const u64 expected_generation = _session_generation;
        const u64 expected_revision = AssetSystem::Get().GetHandle<TerrainAsset>(expected_guid).GetRevision();
        EditorPopup::ShowConfirmAt(Input::GetMousePos(),
            "This edit exceeds the Undo budget. Commit without Undo and clear all Editor command history?",
            [weak, expected_guid, expected_scene, expected_generation, expected_revision, stroke]()
            {
                auto editor = weak.lock();
                if (!editor)
                    return;
                editor->_pending_non_undo_confirmation = false;
                editor->CheckSessionBoundary();
                if (!editor->IsEditingAllowed() || editor->GetAssetGuid() != expected_guid || editor->_context_scene_id != expected_scene ||
                    editor->_session_generation != expected_generation ||
                    AssetSystem::Get().GetHandle<TerrainAsset>(expected_guid).GetRevision() != expected_revision)
                {
                    if (stroke)
                        editor->CancelStroke();
                    else
                        editor->_terrain_session.Cancel();
                    editor->Report("Terrain context changed while confirming; candidate discarded");
                    return;
                }
                const auto committed = stroke ? editor->_terrain_session.CommitStroke(true) : editor->_terrain_session.Commit(true);
                if (stroke)
                {
                    if (committed._success)
                    {
                        editor->_stroke_active = false;
                        editor->CompleteStrokePreview(true);
                    }
                    else
                        editor->CancelStroke();
                }
                editor->Report(committed._message);
                editor->RefreshHistory();
            }, "Commit Without Undo");
        Report("Undo budget exceeded. Confirm the explicit non-Undo publication or cancel.");
    }

    void TerrainAssetEditor::OnUpdate(f32 dt)
    {
        (void) dt;
        CheckSessionBoundary();
        if (_pending_non_undo_confirmation && !UI::UIManager::Get()->GetPopupWidget())
        {
            _pending_non_undo_confirmation = false;
            CancelStroke();
            Report("Non-Undo publication cancelled; no changes were published");
        }
        const u64 revision = AssetSystem::Get().GetHandle<TerrainAsset>(GetAssetGuid()).GetRevision();
        if (_observed_revision != revision)
        {
            _observed_revision = revision;
            RefreshLayers();
            RefreshHistory();
        }
        RefreshStatus();
    }

    void TerrainAssetEditor::CommitLayerConfiguration(TerrainLayer configuration)
    {
        if (_stroke_active)
        {
            Report("Finish or cancel the active Terrain stroke before changing layer settings");
            return;
        }
        if (!IsEditingAllowed())
            return;
        String error;
        const Guid layer_guid = configuration._guid;
        if (!_terrain_session.Begin(GetAssetGuid(), &error) || !_terrain_session.ConfigureLayer(layer_guid, std::move(configuration), &error))
        {
            _terrain_session.Cancel();
            Report(error);
            return;
        }
        CommitSession("Layer settings applied as one Undo; click Save Terrain to persist", false);
    }

    void TerrainAssetEditor::ApplyPendingLayerConfiguration()
    {
        if (!_layer_config_dirty || _pending_layer_config._guid != _layer)
            return;
        _layer_config_dirty = false;
        CommitLayerConfiguration(_pending_layer_config);
    }

    void TerrainAssetEditor::TickBackground(f32 dt)
    {
        (void) dt;
        CheckSessionBoundary();
        RefreshStatus();
    }

    void TerrainAssetEditor::CheckSessionBoundary()
    {
        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        const ObjectId scene_id = scene ? scene->ID() : kInvalidObjectId;
        if (_context_scene_id != scene_id)
        {
            _context_scene_id = scene_id;
            if (_brush_enabled || !_target_entity_guid.IsEmpty())
                ExitEditMode();
        }
        if (!_target_entity_guid.IsEmpty())
        {
            const auto entity = scene != nullptr && scene->ID() == _target_scene_id ? scene->FindEntity(_target_entity_guid) : ECS::kInvalidEntity;
            const auto *component = scene != nullptr && scene->IsValidEntity(entity)
                ? scene->GetRegister().GetComponent<ECS::TerrainComponent>(entity) : nullptr;
            const bool target_valid = scene != nullptr && scene->ID() == _target_scene_id && component != nullptr &&
                component->_terrain.GetGuid() == GetAssetGuid() && component->_visible && scene->IsEntityEnabled(entity) &&
                scene->GetRegister().IsComponentEnabled<ECS::TerrainComponent>(entity);
            if (!IsEditingAllowed() || !target_valid || Selection::FirstEntity() != entity)
            {
                ExitEditMode();
                Report("Terrain edit mode exited because its scene or selected target changed");
                return;
            }
            if (_stroke_active && (scene->ID() != _stroke_scene_id || _stroke_entity != entity ||
                _stroke_asset_guid != component->_terrain.GetGuid()))
                CancelStroke();
        }
        else if (!IsEditingAllowed())
            ExitEditMode();
    }

    void TerrainAssetEditor::RefreshStatus()
    {
        if (!_status || !HasAsset())
            return;
        UpdateTargetHeader();
        const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain)
            return;
        const TerrainData *status_data = &terrain->GetData();
        const u64 revision = AssetSystem::Get().GetHandle<TerrainAsset>(GetAssetGuid()).GetRevision();
        if (const TerrainData *working_data = nullptr; TryGetWorkingTerrain(GetAssetGuid(), revision, working_data))
            status_data = working_data;
        const auto &data = *status_data;
        u32 instances = 0u;
        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (scene)
        {
            for (const auto &component : scene->GetRegister().View<ECS::TerrainComponent>())
                instances += component._terrain.GetGuid() == GetAssetGuid();
        }
        const String stroke = _stroke_active
            ? std::format("Live preview generation {} sequence {} | {} samples / {} touched height blocks / {} weight blocks",
                _stroke_generation, _stroke_preview_sequence, _terrain_session.StrokeSampleCount(),
                _terrain_session.LastResult()._dirty_height_blocks.size(), _terrain_session.LastResult()._dirty_weight_blocks.size())
            : String("Idle");
        String status = std::format("{} x {} samples | {:.1f} x {:.1f} m | CPU revision {} | {} shared instances\n",
            data._height_resolution.x, data._height_resolution.y, data._size.x, data._size.y,
            revision, instances);
        status += std::format("Undo {} / {} bytes | {}\n", _terrain_session.HistoryBytes(), _terrain_session.HistoryLimit(),
            Application::Get()._is_playing_mode ? "Play: baked data only" : !IsEditingAllowed() ? "Read-only" :
                _stroke_active ? "Private stroke: not published" :
                _preview_active ? "Private replay preview" : _target_entity_guid.IsEmpty() ? "No target" :
                    _brush_enabled ? "Editing" : "Ready");
        status += std::format("{}\n{}", stroke, _message);
        if (_status->GetText() != status)
            _status->SetText(status, false);
        TerrainSample sample;
        if (SampleSurface(data, _operation._region._center, sample))
        {
            const String preview = std::format("At ({:.1f}, {:.1f}): height {:.3f} m, slope {:.2f} deg; weights {:.3f}, {:.3f}, {:.3f}, {:.3f}",
                _operation._region._center.x, _operation._region._center.y, sample._position.y, sample._slope_deg,
                sample._weights[0], sample._weights[1], sample._weights[2], sample._weights[3]);
            if (_weights->GetText() != preview)
                _weights->SetText(preview, false);
        }
        if (_history_recipe._base && _selected_history >= 0 && _selected_history < static_cast<i32>(_history_recipe._records.size()) &&
            _history_recipe._records[_selected_history])
        {
            const auto &record = *_history_recipe._records[_selected_history];
            String detail;
            if (record._kind == TerrainRecipeRecord::EKind::kBrushStroke)
                detail = std::format("{} BrushStroke | {} samples", TerrainBrushToolName(record._brush_stroke._settings._tool),
                    record._brush_stroke._samples.size());
            else if (!record._operations.empty())
            {
                const auto &op = record._operations.front();
                detail = record._operations.size() == 1u ? std::format("{} | strength {:.3f}, height {:.3f}, seed {}",
                    TerrainOperationName(op._kind), op._strength, op._height, op._seed) :
                    std::format("Legacy operation stroke | {} operations; first: {}", record._operations.size(), TerrainOperationName(op._kind));
            }
            const String info = std::format("Base {:016x}, baked {:016x}\nRecord {} | {} | {}",
                _history_recipe._base->_content_hash, _history_recipe._baked_content_hash, record._id.ToString(),
                record._enabled ? "enabled" : "disabled", detail);
            if (_history_info->GetText() != info)
                _history_info->SetText(info, false);
        }
        const bool editing = IsEditingAllowed();
        const bool has_selected = _selected_history >= 0;
        const bool selected_single = has_selected && _selected_history < static_cast<i32>(_history_recipe._records.size()) &&
            _history_recipe._records[_selected_history] &&
            _history_recipe._records[_selected_history]->_kind == TerrainRecipeRecord::EKind::kOperations &&
            _history_recipe._records[_selected_history]->_operations.size() == 1u;
        const bool has_records = !_history_recipe._records.empty();
        const bool has_checkpoint = _history_recipe._base && has_records;
        const bool can_earlier = _selected_history > 0;
        const bool can_undo = EditorCommandManager::Get().CanUndo();
        const bool can_redo = EditorCommandManager::Get().CanRedo();
        const u32 enable_mask = (u32(editing) << 0u) | (u32(has_selected) << 1u) | (u32(selected_single) << 2u) |
            (u32(has_checkpoint) << 3u) | (u32(can_earlier) << 4u) | (u32(has_records) << 5u) |
            (u32(_preview_active) << 6u) | (u32(can_undo) << 7u) | (u32(can_redo) << 8u) | (u32(_stroke_active) << 9u);
        if (_last_ui_enable_mask != enable_mask)
        {
            _last_ui_enable_mask = enable_mask;
            auto update_enabled = [&](auto &&self, UI::UIElement *element) -> void
            {
                bool enabled = editing;
                const auto &name = element->Name();
                if (_stroke_active && (name.rfind("Terrain.Brush", 0u) == 0u || name.rfind("Terrain.Mode.", 0u) == 0u ||
                    name.rfind("Terrain.Layer", 0u) == 0u || name == "Terrain.EditMode" || name == "Terrain.Operation" ||
                    name == "Terrain.PaintLayer"))
                    enabled = false;
                else if (name == "Terrain.HistoryEnabled")
                    enabled = enabled && has_selected;
                else if (name == "Terrain.HistoryUpdate")
                    enabled = enabled && selected_single;
                else if (name == "Terrain.HistoryCheckpoint")
                    enabled = enabled && has_checkpoint;
                else if (name == "Terrain.HistoryEarlier")
                    enabled = enabled && can_earlier;
                else if (name == "Terrain.ReplayPreview")
                    enabled = enabled && has_records;
                else if (name == "Terrain.CommitPreview")
                    enabled = enabled && _preview_active;
                else if (name == "Terrain.Undo")
                    enabled = enabled && can_undo;
                else if (name == "Terrain.Redo")
                    enabled = enabled && can_redo;
                element->SetInteractiveEnabled(enabled);
                for (const auto &child : element->GetChildren())
                    self(self, child.get());
            };
            update_enabled(update_enabled, _body);
        }
    }

    void TerrainAssetEditor::RefreshLayers()
    {
        const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain)
            return;
        Vector<String> names;
        i32 selected = 0;
        for (u32 index = 0u; index < terrain->GetData()._layers.size(); ++index)
        {
            const auto &layer = terrain->GetData()._layers[index];
            names.push_back(std::format("{}{}", layer._name, index == 0u ? " (base / erase)" : ""));
            if (layer._guid == _layer)
                selected = static_cast<i32>(index);
        }
        _layers->SetItems(names);
        _layers->SetSelectedIndex(selected, false);
        if (_paint_layer_dropdown != nullptr)
        {
            _paint_layer_dropdown->SetItems(names);
            _paint_layer_dropdown->SetSelectedIndex(selected, false);
        }
        const auto &layer = terrain->GetData()._layers[selected];
        _layer = layer._guid;
        if (_paint_hint != nullptr)
        {
            if (terrain->GetData()._layers.size() < 2u)
                _paint_hint->SetText("Only Base exists and already owns all weight. In Settings > Material layers, click Add Layer, confirm the Recipe reset, then paint the new layer.", false);
            else if (selected == 0)
                _paint_hint->SetText("Base is the erase target. Select another layer to paint; Shift paints Base.", false);
            else
                _paint_hint->SetText(std::format("Painting '{}'. Shift paints Base to erase or restore it.", layer._name), false);
        }
        _pending_layer_config = layer;
        _layer_config_dirty = false;
        _layer_name_input->SetContent(layer._name, false);
        _layer_config_inputs[0]->SetContent(std::format("{:.6g}", layer._tile_size), false);
        _layer_config_inputs[1]->SetContent(std::format("{:.6g}", layer._roughness), false);
        _layer_config_inputs[2]->SetContent(std::format("{:.6g}", layer._normal_strength), false);
        const Guid channels[]{layer._albedo, layer._normal, layer._mask};
        for (u32 channel = 0u; channel < 3u; ++channel)
            _layer_textures[channel]->SetSelectedGuid(channels[channel], false);
    }

    void TerrainAssetEditor::RefreshHistory()
    {
        if (_preview_active)
            return;
        const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain)
            return;
        _history_recipe = terrain->GetRecipe() ? *terrain->GetRecipe() : TerrainRecipe{};
        Vector<String> operations;
        for (u32 index = 0u; index < _history_recipe._records.size(); ++index)
        {
            const auto &record = _history_recipe._records[index];
            if (!record)
                continue;
            String name;
            if (record->_kind == TerrainRecipeRecord::EKind::kBrushStroke)
                name = std::format("{} stroke ({} samples)", TerrainBrushToolName(record->_brush_stroke._settings._tool),
                    record->_brush_stroke._samples.size());
            else if (!record->_operations.empty())
            {
                const auto &operation = record->_operations.front();
                name = record->_operations.size() == 1u ? String(TerrainOperationName(operation._kind)) :
                    std::format("Legacy stroke ({})", record->_operations.size());
            }
            else
                name = "Empty record";
            operations.push_back(std::format("{} {} {}", index + 1u, record->_enabled ? "on" : "off", name));
        }
        _history->SetItems(operations);
        _selected_history = operations.empty() ? -1 : std::clamp(_selected_history, 0, static_cast<i32>(operations.size()) - 1);
        _history->SetSelectedIndex(_selected_history, false);
        if (_selected_history < 0)
        {
            _history->SetDisplayText("No operations");
            _history_info->SetText("The first committed edit records a replayable operation.", false);
        }
        if (_selected_history >= 0 && _selected_history < static_cast<i32>(_history_recipe._records.size()) &&
            _history_recipe._records[_selected_history])
            _history_enabled->SetChecked(_history_recipe._records[_selected_history]->_enabled, false);
        _history_enabled->SetInteractiveEnabled(_selected_history >= 0);
    }

    TerrainOperation TerrainAssetEditor::MakeOperation(Vector2f position, bool brush) const
    {
        auto operation = _operation;
        operation._id = Guid::Generate();
        operation._region._center = position;
        if (brush)
            operation._region._kind = ETerrainRegion::kCircle;
        operation._layer = _layer;
        if (!operation._rules.empty())
            operation._rules[0]._layer = _layer;
        operation._stamp._center = position;
        operation._stamp._rotation_degrees = operation._region._rotation_degrees;
        if (operation._kind == ETerrainOperation::kStamp)
        {
            if (const auto stamp = AssetSystem::Get().LoadSnapshot<TerrainAsset>(_stamp_source))
            {
                operation._stamp._resolution = stamp->GetData()._height_resolution;
                operation._stamp._heights = stamp->GetData()._heights;
                operation._stamp._source_reference = _stamp_source.ToString();
                operation._stamp._content_hash = TerrainStampHash(operation._stamp);
            }
        }
        return operation;
    }

    void TerrainAssetEditor::ApplyParameters()
    {
        if (!IsEditingAllowed())
            return;
        CancelStroke();
        String error;
        const auto operation = MakeOperation(_operation._region._center, false);
        if (!_terrain_session.Begin(GetAssetGuid(), &error) || !_terrain_session.Apply({&operation, 1u}, &error))
        {
            _terrain_session.Cancel();
            Report(error);
            return;
        }
        CommitSession("Committed once; render/collision pending until consumers apply revision");
    }

    void TerrainAssetEditor::PreviewHistory()
    {
        if (!IsEditingAllowed())
            return;
        CancelStroke();
        String error;
        if (!_terrain_session.Begin(GetAssetGuid(), &error) || !_terrain_session.Replay(_history_recipe, &error))
        {
            _terrain_session.Cancel();
            Report(error);
            return;
        }
        _preview_active = true;
        Report(std::format("Replay preview hash {:016x}; {} height / {} weight changes. Not published.",
            TerrainContentHash(_terrain_session.Working()), _terrain_session.LastResult()._changed_samples,
            _terrain_session.LastResult()._changed_weight_texels));
    }

    void TerrainAssetEditor::CommitPreview()
    {
        if (!_preview_active || !IsEditingAllowed())
            return;
        _preview_active = false;
        CommitSession("Replay committed");
    }

    bool TerrainAssetEditor::BeginStroke(SceneManagement::Scene &scene, ECS::Entity entity, Vector2f local_position)
    {
        if (!_brush_enabled || !IsEditingAllowed() || !IsEditTarget(scene, entity) || !scene.IsValidEntity(entity))
            return false;
        if (_stroke_active || _stroke_preview_started)
            CancelStroke();
        const auto *component = scene.GetRegister().GetComponent<ECS::TerrainComponent>(entity);
        if (!component || component->_terrain.GetGuid() != GetAssetGuid())
            return false;
        const auto terrain = component->_terrain.Resolve();
        if (!terrain)
            return false;
        if (_brush_settings._tool == ETerrainBrushTool::kPaint && terrain->GetData()._layers.size() < 2u)
        {
            Report("Paint needs a non-base layer. In Settings > Material layers, click Add Layer first.");
            return false;
        }
        auto settings = _brush_settings;
        settings._layer = _layer;
        if (settings._tool == ETerrainBrushTool::kFlatten && !_flatten_height_fixed)
        {
            TerrainSample sample;
            if (!SampleSurface(terrain->GetData(), local_position, sample))
            {
                Report("Flatten needs a valid first terrain hit");
                return false;
            }
            settings._target_height = sample._position.y;
        }
        String error;
        if (!_terrain_session.Begin(GetAssetGuid(), &error) || !_terrain_session.BeginBrushStroke(settings, &error))
        {
            _terrain_session.Cancel();
            Report(error);
            return false;
        }
        _stroke_asset_guid = GetAssetGuid();
        _stroke_generation = NextTerrainPreviewGeneration();
        _stroke_base_revision = _terrain_session.BaseRevision();
        _stroke_preview_sequence = 0u;
        _stroke_preview_started = false;
        _stroke_scene_id = scene.ID();
        _stroke_entity = entity;
        _active_brush_settings = settings;
        _stroke_sampler.Begin(local_position);
        _stroke_active = true;
        RefreshStatus();
        return true;
    }

    void TerrainAssetEditor::ContinueStroke(Vector2f local_position, f32 dt, bool reverse)
    {
        if (!_stroke_active)
            return;
        const auto &data = _terrain_session.Working();
        const f32 height_dx = data._size.x / (data._height_resolution.x - 1u);
        const f32 height_dz = data._size.y / (data._height_resolution.y - 1u);
        const f32 weight_dx = data._size.x / data._weight_resolution.x;
        const f32 weight_dz = data._size.y / data._weight_resolution.y;
        const f32 grid_spacing = std::min({height_dx, height_dz, weight_dx, weight_dz});
        const f32 max_distance = std::max(0.01f, std::min(_active_brush_settings._radius * 0.25f, grid_spacing * 0.5f));
        Vector<TerrainStrokeSample> samples;
        String error;
        const u8 flags = reverse ? static_cast<u8>(ETerrainStrokeSampleFlag::kReverse) : 0u;
        if (!_stroke_sampler.AddFrame(local_position, dt, max_distance, flags, samples, &error))
        {
            if (error.find("sample limit") != String::npos)
            {
                ApplyBrushSamples(samples);
                FinishStroke(local_position, reverse);
                Report(error);
            }
            else
            {
                CancelStroke();
                Report(error);
            }
            return;
        }
        ApplyBrushSamples(samples);
    }

    void TerrainAssetEditor::BreakStrokePath()
    {
        Vector<TerrainStrokeSample> samples;
        String error;
        if (!_stroke_sampler.BreakPath(samples, &error) || !ApplyBrushSamples(samples))
        {
            if (_stroke_active)
                CancelStroke();
            Report(error);
        }
    }

    void TerrainAssetEditor::FinishStroke(Vector2f local_position, bool reverse)
    {
        if (!_stroke_active)
            return;
        CheckSessionBoundary();
        if (!_stroke_active)
            return;
        const auto &data = _terrain_session.Working();
        const f32 height_dx = data._size.x / (data._height_resolution.x - 1u);
        const f32 height_dz = data._size.y / (data._height_resolution.y - 1u);
        const f32 weight_dx = data._size.x / data._weight_resolution.x;
        const f32 weight_dz = data._size.y / data._weight_resolution.y;
        const f32 max_distance = std::max(0.01f, std::min(_active_brush_settings._radius * 0.25f,
            std::min({height_dx, height_dz, weight_dx, weight_dz}) * 0.5f));
        Vector<TerrainStrokeSample> samples;
        String error;
        const u8 flags = reverse ? static_cast<u8>(ETerrainStrokeSampleFlag::kReverse) : 0u;
        if (!_stroke_sampler.Finish(local_position, max_distance, flags, samples, &error) || !ApplyBrushSamples(samples))
        {
            if (_stroke_active)
            {
                CancelStroke();
                Report(error);
            }
            return;
        }
        CommitSession("Stroke committed as one Undo; click Save Terrain to persist it", true);
    }

    void TerrainAssetEditor::CancelStroke()
    {
        CompleteStrokePreview(false);
        ++_session_generation;
        _pending_non_undo_confirmation = false;
        _stroke_active = false;
        _stroke_sampler = {};
        _preview_active = false;
        _stroke_base_revision = 0u;
        _stroke_asset_guid = Guid::EmptyGuid();
        _terrain_session.Cancel();
    }

    void TerrainAssetEditor::ResetBase(TerrainData data, Guid select_layer)
    {
        if (!IsEditingAllowed())
            return;
        CheckSessionBoundary();
        CancelStroke();
        const auto weak = Weak<TerrainAssetEditor>(std::dynamic_pointer_cast<TerrainAssetEditor>(SharedFromThis()));
        const Guid expected_guid = GetAssetGuid();
        const ObjectId expected_scene = _context_scene_id;
        const u64 expected_generation = _session_generation;
        const u64 expected_revision = AssetSystem::Get().GetHandle<TerrainAsset>(GetAssetGuid()).GetRevision();
        EditorPopup::ShowConfirmAt(Input::GetMousePos(), "Clear recipe history?",
            [weak, expected_guid, expected_scene, expected_generation, expected_revision, select_layer, data = std::move(data)]() mutable
            {
                auto editor = weak.lock();
                if (!editor)
                    return;
                editor->CheckSessionBoundary();
                if (!editor->IsEditingAllowed() || editor->GetAssetGuid() != expected_guid || editor->_context_scene_id != expected_scene ||
                    editor->_session_generation != expected_generation)
                {
                    editor->Report("Terrain editing context changed while confirming; candidate discarded");
                    return;
                }
                if (AssetSystem::Get().GetHandle<TerrainAsset>(expected_guid).GetRevision() != expected_revision)
                {
                    editor->Report("Asset changed while confirming replacement; candidate discarded");
                    return;
                }
                editor->CancelStroke();
                String error;
                if (!editor->_terrain_session.Begin(editor->GetAssetGuid(), &error, true) || !editor->_terrain_session.ResetBase(std::move(data), &error))
                {
                    editor->_terrain_session.Cancel();
                    editor->Report(error);
                    return;
                }
                if (!select_layer.IsEmpty())
                    editor->_layer = select_layer;
                editor->CommitSession("New base committed; save explicitly");
            }, "Replace Base");
    }

    void TerrainAssetEditor::AddLayer()
    {
        const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain || terrain->GetData()._layers.size() >= 4u)
        {
            Report("Terrain supports at most four layers");
            return;
        }
        auto data = terrain->GetData();
        TerrainLayer layer;
        layer._guid = Guid::Generate();
        layer._name = std::format("Layer {}", data._layers.size() + 1u);
        data._layers.push_back(layer);
        ResetBase(std::move(data), layer._guid);
    }

    void TerrainAssetEditor::ImportRaw()
    {
        const auto terrain = AssetSystem::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain || _import_uri.rfind("project://", 0u) != 0u)
        {
            Report("Import requires a project:// resource URI");
            return;
        }
        Path path;
        if (!AssetSystem::Get().Storage().Resolve(_import_uri, path))
        {
            Report("Import URI is outside the mounted resource root");
            return;
        }
        std::error_code canonical_error;
        const Path root = std::filesystem::weakly_canonical(AssetSystem::Get().Storage().Root(EAssetDomain::kProject), canonical_error);
        if (canonical_error)
        {
            Report("Project root could not be canonicalized");
            return;
        }
        const Path physical = std::filesystem::weakly_canonical(path, canonical_error);
        const Path relative = physical.lexically_relative(root);
        if (canonical_error || relative.empty() || relative.is_absolute() || *relative.begin() == "..")
        {
            Report("Raw input is outside the canonical project asset root");
            return;
        }
        auto data = terrain->GetData();
        const u64 expected = data._heights.size() * (_import_encoding == 0 ? 2u : 4u);
        std::error_code file_error;
        if (std::filesystem::file_size(path, file_error) != expected || file_error)
        {
            Report("Raw input length must match the existing resolution");
            return;
        }
        Vector<u8> bytes(static_cast<size_t>(expected));
        std::ifstream input(path, std::ios::binary);
        if (!input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        {
            Report("Raw input could not be read");
            return;
        }
        String error;
        if (!ImportTerrainHeights(bytes, _import_encoding == 0 ? ETerrainHeightEncoding::kR16Unorm : ETerrainHeightEncoding::kFloat32,
            0.0f, _operation._height, data, &error))
        {
            Report(error);
            return;
        }
        data._import_source = _import_uri;
        ResetBase(std::move(data));
    }
}
