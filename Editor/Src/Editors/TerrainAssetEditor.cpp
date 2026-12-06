#include "Editors/TerrainAssetEditor.h"
#include "Common/EditorPopup.h"
#include "Common/Selection.h"
#include "Dock/DockManager.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/Utils.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "Terrain/TerrainQuery.h"
#include "UI/UIFramework.h"
#include "Widgets/RenderView.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace Ailu::Editor
{
    namespace
    {
        const Vector<String> kOperationNames{"Set Height", "Raise / Lower", "Flatten", "Smooth", "Noise", "Stamp", "Paint Layer", "Paint By Rule"};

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

    TerrainAssetEditor::TerrainAssetEditor() : AssetEditor("Terrain Editor", {540.0f, 740.0f})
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
            Report(SaveTerrain() ? "Saved baked terrain + recipe" : "Save failed; dirty retained");
        const auto record = GetAssetRecord();
        SetTitle("Terrain Editor - " + (record ? record->_name : GetAssetGuid().ToString()) + (IsDirty() ? " *" : ""));
        OnUpdate(dt);
    }

    bool TerrainAssetEditor::SaveTerrain()
    {
        CancelStroke();
        String error;
        if (_terrain_session.AssetGuid() != GetAssetGuid())
        {
            if (!_terrain_session.Begin(GetAssetGuid(), &error))
            {
                Report(error);
                return false;
            }
            _terrain_session.Cancel();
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
            Report("Stop Play mode before closing a Terrain editor with unsaved changes");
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
        const auto terrain = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain)
            return false;
        _operation._region._center = terrain->GetData()._size * 0.5f;
        _center_inputs[0]->SetContent(std::format("{}", _operation._region._center.x), false);
        _center_inputs[1]->SetContent(std::format("{}", _operation._region._center.y), false);
        _observed_revision = 0u;
        const auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        _context_scene_id = scene ? scene->ID() : kInvalidObjectId;
        RefreshLayers();
        RefreshHistory();
        RefreshStatus();
        return true;
    }

    void TerrainAssetEditor::OnClose()
    {
        SetBrushEnabled(false);
        CancelStroke();
    }

    void TerrainAssetEditor::OnAssetReloaded()
    {
        // A foreign publication invalidates preview; a command's own Commit ends its session before the next input.
        if (_stroke_active || _preview_active)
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
        auto *actions = TerrainActions(_body);
        TerrainButton(actions, "Terrain.Save", "Save", [this]()
        {
            CancelStroke();
            Report(SaveTerrain() ? "Saved baked terrain + recipe" : "Save failed; dirty retained");
        });
        TerrainButton(actions, "Terrain.Undo", "Undo", [this]() { CancelStroke(); Report(EditorCommandManager::Get().Undo()._message); });
        TerrainButton(actions, "Terrain.Redo", "Redo", [this]() { CancelStroke(); Report(EditorCommandManager::Get().Redo()._message); });
        TerrainButton(actions, "Terrain.Cancel", "Cancel Preview", [this]() { CancelStroke(); Report("Preview cancelled"); });
        _status = _body->AddChild<EditorText>();
        _status->Name("Terrain.Status");
        _status->SetAutoWrap(true);
        StyleEditorText(_status, true);
        _status->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin({0, 4, 0, 8});

        AddSectionTitle(_body, "SCULPT / PAINT");
        auto *tool = AddDropdownRow(_body, "Operation", kOperationNames);
        tool->Name("Terrain.Operation");
        tool->SetSelectedIndex(static_cast<i32>(_operation._kind), false);
        tool->_on_selected_changed += [this](i32 index)
        {
            SetBrushEnabled(false);
            if (index >= 0 && index < static_cast<i32>(kOperationNames.size()))
                _operation._kind = static_cast<ETerrainOperation>(index);
        };
        _brush_checkbox = AddCheckBoxRow(_body, "Brush in SceneView", false);
        _brush_checkbox->Name("Terrain.BrushEnabled");
        _brush_checkbox->_on_click += [this](bool enabled) { SetBrushEnabled(enabled); };
        auto *region = AddDropdownRow(_body, "Region", {"All", "Rectangle", "Circle", "Polygon"});
        region->Name("Terrain.Region");
        region->SetSelectedIndex(static_cast<i32>(_operation._region._kind), false);
        region->_on_selected_changed += [this](i32 index) { _operation._region._kind = static_cast<ETerrainRegion>(index); };
        _center_inputs[0] = AddFloatInputRow(_body, "Center X (m)", "64", [this](f32 value) { _operation._region._center.x = value; });
        _center_inputs[0]->Name("Terrain.CenterX");
        _center_inputs[1] = AddFloatInputRow(_body, "Center Z (m)", "64", [this](f32 value) { _operation._region._center.y = value; });
        _center_inputs[1]->Name("Terrain.CenterZ");
        AddFloatInputRow(_body, "Radius (m)", "8", [this](f32 value) { _operation._region._radius = value; })->Name("Terrain.Radius");
        AddFloatInputRow(_body, "Width (m)", "10", [this](f32 value) { _operation._region._size.x = value; });
        AddFloatInputRow(_body, "Depth (m)", "10", [this](f32 value) { _operation._region._size.y = value; });
        AddFloatInputRow(_body, "Rotation (deg)", "0", [this](f32 value) { _operation._region._rotation_degrees = value; });
        AddFloatInputRow(_body, "Falloff (m)", "2", [this](f32 value) { _operation._region._falloff = value; })->Name("Terrain.Falloff");
        AddFloatSliderRow(_body, "Strength", 0.0f, 1.0f, 1.0f, [this](f32 value) { _operation._strength = value; })->Name("Terrain.Strength");
        AddFloatInputRow(_body, "Height / Delta (m)", "1", [this](f32 value) { _operation._height = value; })->Name("Terrain.Height");
        AddFloatInputRow(_body, "Smooth radius (m)", "2", [this](f32 value) { _operation._smooth_radius = value; });
        AddTextInputRow(_body, "Polygon x,z;...", "", [this](const String &text)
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
        auto *apply_row = TerrainActions(_body);
        TerrainButton(apply_row, "Terrain.Apply", "Apply Parameters", [this]() { ApplyParameters(); });

        auto *noise_section = _body->AddChild<UI::CollapsibleView>("Noise / Stamp");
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

        AddSectionTitle(_body, "MATERIAL");
        _layers = AddDropdownRow(_body, "Layer", {});
        _layers->Name("Terrain.Layer");
        _layers->_on_selected_changed += [this](i32 index)
        {
            const auto terrain = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
            if (terrain && index >= 0 && index < static_cast<i32>(terrain->GetData()._layers.size()))
            {
                _layer = terrain->GetData()._layers[index]._guid;
                RefreshLayers();
            }
        };
        for (u32 channel = 0u; channel < 3u; ++channel)
        {
            const char *labels[] = {"Albedo", "Normal", "Mask"};
            auto *texture = AddObjectAssetDropdownRow(_body, labels[channel], Render::Texture2D::StaticType());
            _layer_textures[channel] = texture;
            texture->Name(String("Terrain.LayerTexture.") + labels[channel]);
            texture->_on_object_asset_selected += [this, channel](const Guid &guid, const Ref<Object> &)
            {
                const auto terrain = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
                if (!terrain || !IsEditingAllowed())
                    return;
                auto data = terrain->GetData();
                for (auto &layer : data._layers)
                {
                    if (layer._guid != _layer)
                        continue;
                    Guid *channels[] = {&layer._albedo, &layer._normal, &layer._mask};
                    *channels[channel] = guid;
                    // The asset picker closes its own popup after this callback. Open confirmation on the next UI update.
                    _pending_base = std::move(data);
                    _pending_base_guid = GetAssetGuid();
                    _pending_base_revision = ResourceMgr::Get().GetAssetHandle<TerrainAsset>(GetAssetGuid()).GetRevision();
                    return;
                }
            };
        }
        auto *base_help = _body->AddChild<EditorText>("New base clears recipe history. Undo restores the prior base and history.");
        base_help->SetAutoWrap(true);
        auto *material_actions = TerrainActions(_body);
        TerrainButton(material_actions, "Terrain.AddLayer", "Add Layer", [this]() { AddLayer(); });
        _weights = _body->AddChild<EditorText>();
        _weights->Name("Terrain.WeightPreview");
        _weights->SetAutoWrap(true);
        StyleEditorText(_weights, true);
        auto *rules = _body->AddChild<UI::CollapsibleView>("Material Rule (later operations override)");
        rules->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *rule_body = rules->GetContent()->AddChild<UI::VerticalBox>();
        AddFloatInputRow(rule_body, "Min height (m)", "-10000", [this](f32 value) { _operation._rules[0]._min_height = value; });
        AddFloatInputRow(rule_body, "Max height (m)", "10000", [this](f32 value) { _operation._rules[0]._max_height = value; });
        AddFloatInputRow(rule_body, "Height feather (m)", "0", [this](f32 value) { _operation._rules[0]._height_feather = value; });
        AddFloatInputRow(rule_body, "Min slope (deg)", "0", [this](f32 value) { _operation._rules[0]._min_slope = value; });
        AddFloatInputRow(rule_body, "Max slope (deg)", "90", [this](f32 value) { _operation._rules[0]._max_slope = value; });
        AddFloatInputRow(rule_body, "Slope feather (deg)", "0", [this](f32 value) { _operation._rules[0]._slope_feather = value; });
        AddCheckBoxRow(rule_body, "Reset to base", false)->_on_click += [this](bool value) { _operation._reset_to_base = value; };

        AddSectionTitle(_body, "EDIT HISTORY");
        _history = AddDropdownRow(_body, "Operation", {});
        _history->Name("Terrain.History");
        _history->_on_selected_changed += [this](i32 index)
        {
            _selected_history = index;
            if (index >= 0 && index < static_cast<i32>(_history_recipe._operations.size()))
                _history_enabled->SetChecked(_history_recipe._operations[index]._enabled, false);
            RefreshStatus();
        };
        _history_enabled = AddCheckBoxRow(_body, "Enabled", true);
        _history_enabled->Name("Terrain.HistoryEnabled");
        _history_enabled->_on_click += [this](bool enabled)
        {
            if (_selected_history >= 0 && _selected_history < static_cast<i32>(_history_recipe._operations.size()))
                _history_recipe._operations[_selected_history]._enabled = enabled;
        };
        _history_info = _body->AddChild<EditorText>();
        _history_info->SetAutoWrap(true);
        _history_info->Name("Terrain.HistoryInfo");
        StyleEditorText(_history_info, true);
        auto *history_actions = TerrainActions(_body);
        TerrainButton(history_actions, "Terrain.HistoryUpdate", "Use Parameters", [this]()
        {
            if (_selected_history < 0 || _selected_history >= static_cast<i32>(_history_recipe._operations.size()))
                return;
            auto &previous = _history_recipe._operations[_selected_history];
            auto replacement = MakeOperation(_operation._region._center, false);
            replacement._id = previous._id;
            replacement._enabled = previous._enabled;
            previous = std::move(replacement);
            Report("Parameters staged. Preview Replay then Commit.");
        });
        TerrainButton(history_actions, "Terrain.HistoryEarlier", "Earlier", [this]()
        {
            if (_selected_history > 0)
            {
                std::swap(_history_recipe._operations[_selected_history], _history_recipe._operations[_selected_history - 1]);
                --_selected_history;
                Report("Order staged. Preview Replay then Commit.");
            }
        });
        auto *replay_actions = TerrainActions(_body);
        TerrainButton(replay_actions, "Terrain.ReplayPreview", "Preview Replay", [this]() { PreviewHistory(); });
        TerrainButton(replay_actions, "Terrain.CommitPreview", "Commit Preview", [this]() { CommitPreview(); });

        auto *import_section = _body->AddChild<UI::CollapsibleView>("Import / Reset Base");
        import_section->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        import_section->SetCollapsed(true);
        auto *import_body = import_section->GetContent()->AddChild<UI::VerticalBox>();
        AddTextInputRow(import_body, "Raw project URI", "", [this](const String &value) { _import_uri = value; })->Name("Terrain.ImportUri");
        AddDropdownRow(import_body, "Encoding", {"R16 UNorm", "Float32 LE"})->_on_selected_changed += [this](i32 index) { _import_encoding = index; };
        auto *import_actions = TerrainActions(import_body);
        TerrainButton(import_actions, "Terrain.ImportRaw", "Import Raw", [this]() { ImportRaw(); });
        TerrainButton(import_actions, "Terrain.ResetBase", "Reset Recipe to Current", [this]()
        {
            if (const auto terrain = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid()))
                ResetBase(terrain->GetData());
        });
        ApplyEditorPropertyStyles(_body);
    }

    bool TerrainAssetEditor::IsEditingAllowed() const
    {
        return HasAsset() && !Application::Get()._is_playing_mode;
    }

    void TerrainAssetEditor::Report(String message)
    {
        _message = std::move(message);
        RefreshStatus();
    }

    void TerrainAssetEditor::OnUpdate(f32 dt)
    {
        (void) dt;
        CheckSessionBoundary();
        ProcessPendingBase();
        const u64 revision = ResourceMgr::Get().GetAssetHandle<TerrainAsset>(GetAssetGuid()).GetRevision();
        if (_observed_revision != revision)
        {
            _observed_revision = revision;
            RefreshLayers();
            RefreshHistory();
        }
        RefreshStatus();
    }

    void TerrainAssetEditor::ProcessPendingBase()
    {
        // Consume after the asset picker has closed, including while its owner has lost focus.
        if (_pending_base && !UI::UIManager::Get()->GetPopupWidget())
        {
            auto data = std::move(*_pending_base);
            _pending_base.reset();
            if (IsEditingAllowed() && GetAssetGuid() == _pending_base_guid &&
                ResourceMgr::Get().GetAssetHandle<TerrainAsset>(GetAssetGuid()).GetRevision() == _pending_base_revision)
                ResetBase(std::move(data));
            else
                Report("Asset changed before confirming layer edits; candidate discarded");
        }
    }

    void TerrainAssetEditor::TickBackground(f32 dt)
    {
        (void) dt;
        CheckSessionBoundary();
        ProcessPendingBase();
        RefreshStatus();
    }

    void TerrainAssetEditor::CheckSessionBoundary()
    {
        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        const ObjectId scene_id = scene ? scene->ID() : kInvalidObjectId;
        if (_context_scene_id != scene_id)
        {
            _context_scene_id = scene_id;
            CancelStroke();
        }
        const auto *component = _stroke_active && scene && scene->IsValidEntity(_stroke_entity) ?
            scene->GetRegister().GetComponent<ECS::TerrainComponent>(_stroke_entity) : nullptr;
        if (!IsEditingAllowed() || (_stroke_active && (!scene || scene->ID() != _stroke_scene_id ||
            Selection::FirstEntity() != _stroke_entity || !component || component->_terrain.GetGuid() != GetAssetGuid())))
            CancelStroke();
        if (Input::IsKeyDownAccurate(EKey::kESCAPE))
            CancelStroke();
    }

    void TerrainAssetEditor::RefreshStatus()
    {
        if (!_status || !HasAsset())
            return;
        const auto terrain = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain)
            return;
        const auto &data = terrain->GetData();
        u32 instances = 0u;
        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (scene)
        {
            for (const auto &component : scene->GetRegister().View<ECS::TerrainComponent>())
                instances += component._terrain.GetGuid() == GetAssetGuid();
        }
        const String status = std::format("{} x {} samples | {:.1f} x {:.1f} m | CPU revision {} | {} shared instances\nUndo {} / {} bytes | {}\n{}",
            data._height_resolution.x, data._height_resolution.y, data._size.x, data._size.y,
            ResourceMgr::Get().GetAssetHandle<TerrainAsset>(GetAssetGuid()).GetRevision(), instances,
            _terrain_session.HistoryBytes(), _terrain_session.HistoryLimit(),
            !IsEditingAllowed() ? "Play: baked data only" : _stroke_active ? "Private stroke: not published" :
                _preview_active ? "Private replay preview" : "Edit mode",
            _message);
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
        if (_selected_history >= 0 && _selected_history < static_cast<i32>(_history_recipe._operations.size()))
        {
            const auto &op = _history_recipe._operations[_selected_history];
            _history_info->SetText(std::format("Base {:016x}, baked {:016x}\nID {} | {} | strength {:.3f}, height {:.3f}, seed {}",
                _history_recipe._base_hash, _history_recipe._baked_content_hash, op._id.ToString(),
                kOperationNames[static_cast<u32>(op._kind)], op._strength, op._height, op._seed), false);
        }
        const bool editing = IsEditingAllowed();
        auto update_enabled = [&](auto &&self, UI::UIElement *element) -> void
        {
            bool enabled = editing;
            const auto &name = element->Name();
            if (name == "Terrain.HistoryEnabled" || name == "Terrain.HistoryUpdate")
                enabled = enabled && _selected_history >= 0;
            else if (name == "Terrain.HistoryEarlier")
                enabled = enabled && _selected_history > 0;
            else if (name == "Terrain.ReplayPreview")
                enabled = enabled && !_history_recipe._operations.empty();
            else if (name == "Terrain.CommitPreview")
                enabled = enabled && _preview_active;
            else if (name == "Terrain.Undo")
                enabled = enabled && EditorCommandManager::Get().CanUndo();
            else if (name == "Terrain.Redo")
                enabled = enabled && EditorCommandManager::Get().CanRedo();
            element->SetInteractiveEnabled(enabled);
            for (const auto &child : element->GetChildren())
                self(self, child.get());
        };
        update_enabled(update_enabled, _body);
    }

    void TerrainAssetEditor::RefreshLayers()
    {
        const auto terrain = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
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
        const auto &layer = terrain->GetData()._layers[selected];
        _layer = layer._guid;
        const Guid channels[]{layer._albedo, layer._normal, layer._mask};
        for (u32 channel = 0u; channel < 3u; ++channel)
            _layer_textures[channel]->SetSelectedGuid(channels[channel], false);
    }

    void TerrainAssetEditor::RefreshHistory()
    {
        if (_preview_active)
            return;
        const auto terrain = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain)
            return;
        String error;
        _history_recipe = {};
        if (!terrain->GetData()._recipe_json.empty() && !DeserializeTerrainRecipe(terrain->GetData()._recipe_json, _history_recipe, &error))
            _message = "Recipe invalid: " + error;
        Vector<String> operations;
        for (u32 index = 0u; index < _history_recipe._operations.size(); ++index)
        {
            const auto &operation = _history_recipe._operations[index];
            operations.push_back(std::format("{} {} {}", index + 1u, operation._enabled ? "on" : "off", kOperationNames[static_cast<u32>(operation._kind)]));
        }
        _history->SetItems(operations);
        _selected_history = operations.empty() ? -1 : std::clamp(_selected_history, 0, static_cast<i32>(operations.size()) - 1);
        _history->SetSelectedIndex(_selected_history, false);
        if (_selected_history < 0)
        {
            _history->SetDisplayText("No operations");
            _history_info->SetText("The first committed edit records a replayable operation.", false);
        }
        if (_selected_history >= 0)
            _history_enabled->SetChecked(_history_recipe._operations[_selected_history]._enabled, false);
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
            if (const auto stamp = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(_stamp_source))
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
        const auto result = _terrain_session.Commit();
        Report(result._success ? "Committed once; render/collision pending until consumers apply revision" : result._message);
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
        const auto result = _terrain_session.Commit();
        Report(result._success ? "Replay committed" : result._message);
        RefreshHistory();
    }

    void TerrainAssetEditor::SetBrushEnabled(bool enabled)
    {
        if (!enabled)
            CancelStroke();
        if (enabled && (_operation._kind == ETerrainOperation::kNoise || _operation._kind == ETerrainOperation::kStamp ||
            _operation._kind == ETerrainOperation::kPaintByRule))
        {
            _brush_checkbox->SetChecked(false, false);
            Report("Noise, Stamp and material rules use Apply Parameters. Choose Raise/Lower, Flatten, Smooth or Paint for a stroke.");
            return;
        }
        _brush_enabled = enabled && IsEditingAllowed();
        _brush_checkbox->SetChecked(_brush_enabled, false);
        if (!_brush_enabled)
            return;
        auto *view = dynamic_cast<SceneView *>(DockManager::Get().FindDockWindow("Ailu::Editor::SceneView"));
        if (!view)
        {
            _brush_enabled = false;
            _brush_checkbox->SetChecked(false, false);
            Report("Open SceneView before enabling the brush");
            return;
        }
        view->SetTerrainEditor(std::dynamic_pointer_cast<TerrainAssetEditor>(SharedFromThis()));
        Report("Select a Terrain instance using this asset. Left drag sculpts; Esc cancels. Lower uses a negative delta.");
    }

    bool TerrainAssetEditor::BeginStroke(SceneManagement::Scene &scene, ECS::Entity entity, Vector2f local_position)
    {
        if (!_brush_enabled || !IsEditingAllowed() || !scene.IsValidEntity(entity))
            return false;
        CancelStroke();
        const auto *component = scene.GetRegister().GetComponent<ECS::TerrainComponent>(entity);
        if (!component || component->_terrain.GetGuid() != GetAssetGuid())
            return false;
        String error;
        if (!_terrain_session.Begin(GetAssetGuid(), &error))
        {
            Report(error);
            return false;
        }
        _stroke_scene_id = scene.ID();
        _stroke_entity = entity;
        _stroke_last = local_position;
        _stroke_distance = 0.0f;
        _stroke_spacing = std::max(0.1f, _operation._region._radius * 0.25f);
        _stroke_active = true;
        _stroke_break = false;
        _stroke_operations.push_back(MakeOperation(local_position, true));
        return true;
    }

    void TerrainAssetEditor::ContinueStroke(Vector2f local_position)
    {
        if (!_stroke_active)
            return;
        if (_stroke_break)
        {
            _stroke_break = false;
            _stroke_last = local_position;
            if (_stroke_operations.size() >= 4096u)
            {
                CancelStroke();
                Report("Stroke budget exceeded; no changes published");
                return;
            }
            _stroke_operations.push_back(MakeOperation(local_position, true));
            return;
        }        const Vector2f delta = local_position - _stroke_last;
        const f32 distance = std::sqrt(delta.x * delta.x + delta.y * delta.y);
        if (!std::isfinite(distance) || distance < 1e-6f)
            return;
        f32 offset = _stroke_spacing - _stroke_distance;
        while (offset <= distance)
        {
            if (_stroke_operations.size() >= 4096u)
            {
                CancelStroke();
                Report("Stroke budget exceeded; no changes published");
                return;
            }
            _stroke_operations.push_back(MakeOperation(_stroke_last + delta * (offset / distance), true));
            offset += _stroke_spacing;
        }
        _stroke_distance = std::fmod(_stroke_distance + distance, _stroke_spacing);
        _stroke_last = local_position;
    }

    void TerrainAssetEditor::FinishStroke()
    {
        if (!_stroke_active)
            return;
        CheckSessionBoundary();
        if (!_stroke_active)
            return;
        _stroke_active = false;
        String error;
        if (!_terrain_session.Apply(_stroke_operations, &error))
        {
            CancelStroke();
            Report(error);
            return;
        }
        const auto result = _terrain_session.Commit();
        _stroke_operations.clear();
        Report(result._success ? "Stroke committed as one Undo; derived versions pending" : result._message);
    }

    void TerrainAssetEditor::CancelStroke()
    {
        ++_session_generation;
        _stroke_active = false;
        _preview_active = false;
        _stroke_operations.clear();
        _pending_base.reset();
        _terrain_session.Cancel();
    }

    void TerrainAssetEditor::ResetBase(TerrainData data)
    {
        if (!IsEditingAllowed())
            return;
        CheckSessionBoundary();
        CancelStroke();
        const auto weak = Weak<TerrainAssetEditor>(std::dynamic_pointer_cast<TerrainAssetEditor>(SharedFromThis()));
        const Guid expected_guid = GetAssetGuid();
        const ObjectId expected_scene = _context_scene_id;
        const u64 expected_generation = _session_generation;
        const u64 expected_revision = ResourceMgr::Get().GetAssetHandle<TerrainAsset>(GetAssetGuid()).GetRevision();
        EditorPopup::ShowConfirmAt(Input::GetMousePos(), "Clear recipe history?",
            [weak, expected_guid, expected_scene, expected_generation, expected_revision, data = std::move(data)]() mutable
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
                if (ResourceMgr::Get().GetAssetHandle<TerrainAsset>(expected_guid).GetRevision() != expected_revision)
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
                const auto result = editor->_terrain_session.Commit();
                editor->Report(result._success ? "New base committed; save explicitly" : result._message);
            }, "Replace Base");
    }

    void TerrainAssetEditor::AddLayer()
    {
        const auto terrain = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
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
        ResetBase(std::move(data));
    }

    void TerrainAssetEditor::ImportRaw()
    {
        const auto terrain = ResourceMgr::Get().LoadSnapshot<TerrainAsset>(GetAssetGuid());
        if (!terrain || _import_uri.rfind("project://", 0u) != 0u)
        {
            Report("Import requires a project:// resource URI");
            return;
        }
        Path path;
        if (!ResourceMgr::Get().Storage().Resolve(_import_uri, path))
        {
            Report("Import URI is outside the mounted resource root");
            return;
        }
        std::error_code canonical_error;
        const Path root = std::filesystem::weakly_canonical(ResourceMgr::Get().Storage().Root(EAssetDomain::kProject), canonical_error);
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