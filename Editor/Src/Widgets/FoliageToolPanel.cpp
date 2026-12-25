#include "Widgets/FoliageToolPanel.h"
#include "Common/Selection.h"
#include "Common/Undo.h"
#include "Automation/AutomationCommand.h"
#include "Dock/DockManager.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/StringUtils.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Scene/Scene.h"
#include "Terrain/TerrainInstanceQuery.h"
#include "Terrain/TerrainScatter.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"
#include <algorithm>
#include <cmath>
#include <format>

namespace Ailu::Editor
{
    using namespace SceneManagement;
    using namespace UI;

    namespace
    {
        UI::Button *FoliageButton(UI::UIElement *parent, const String &name, const String &label, const std::function<void()> &action)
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

        UI::HorizontalBox *FoliageActionRow(UI::UIElement *parent)
        {
            auto *row = parent->AddChild<UI::HorizontalBox>();
            row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            return row;
        }

        bool ParsePanelFloat(const UI::InputBlock *input, f32 &value)
        {
            if (input == nullptr)
                return false;
            const auto parsed = StringUtils::ParseFloat(input->GetContent());
            if (!parsed.has_value() || !std::isfinite(parsed.value()))
                return false;
            value = parsed.value();
            return true;
        }

        u64 HashRecipeText(const String &text)
        {
            u64 hash = 1469598103934665603ull;
            for (const auto ch : text)
            {
                hash ^= static_cast<u8>(ch);
                hash *= 1099511628211ull;
            }
            return hash;
        }

        void ExtractScatterYawTilt(const Math::Quaternion &rotation, f32 &yaw_rad, f32 &tilt_rad)
        {
            const Math::Vector3f up = rotation * Math::Vector3f::kUp;
            tilt_rad = std::clamp(std::acos(std::clamp(up.y, -1.0f, 1.0f)), -0.5f, 0.5f);
            const f32 horizontal = std::hypot(up.x, up.z);
            if (horizontal > 1e-4f)
                yaw_rad = std::atan2(up.x, up.z);
            else
            {
                const Math::Vector3f forward = rotation * Math::Vector3f::kForward;
                yaw_rad = std::atan2(forward.x, forward.z);
            }
        }

        class FoliageBakePanelCommand final : public IEditorCommand
        {
        public:
            FoliageBakePanelCommand(SceneManagement::Scene &scene, ECS::Entity entity, ECS::FoliageComponent before,
                                    ECS::FoliageComponent after)
                : _scene_lifetime(scene.LifetimeReference()), _scene_guid(scene.AssetGuid()), _entity(entity),
                  _entity_guid(scene.GetEntityGuid(entity)), _before(std::move(before)), _after(std::move(after))
            {
            }
            EditorCommandResult Validate(EditorCommandContext &context) override
            {
                const auto lifetime = _scene_lifetime.lock();
                auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
                if (scene == nullptr || scene->AssetGuid() != _scene_guid ||
                    (context._scene != nullptr && context._scene != scene))
                    return {false, "scene_revision_conflict", "The original Foliage target is unavailable"};
                if (!scene->IsValidEntity(_entity) || scene->IsEntityPendingDelete(_entity))
                    return {false, "scene_revision_conflict", "The original Foliage target is unavailable"};
                const Guid *guid = scene->FindEntityGuid(_entity);
                if (guid == nullptr || *guid != _entity_guid ||
                    scene->GetRegister().GetComponent<ECS::FoliageComponent>(_entity) == nullptr)
                    return {false, "scene_revision_conflict", "The original Foliage target is unavailable"};
                return {true, {}, {}};
            }
            EditorCommandResult Execute(EditorCommandContext &) override { return Apply(false); }
            EditorCommandResult Undo(EditorCommandContext &) override { return Apply(true); }
            StringView Name() const override { return "FoliageScatterBake"; }

        private:
            EditorCommandResult Apply(bool undo)
            {
                const auto lifetime = _scene_lifetime.lock();
                auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
                if (scene == nullptr || scene->AssetGuid() != _scene_guid || !scene->IsValidEntity(_entity) ||
                    scene->IsEntityPendingDelete(_entity))
                    return {false, "scene_revision_conflict", "The original Foliage target is unavailable"};
                const Guid *guid = scene->FindEntityGuid(_entity);
                auto *component = scene->GetRegister().GetComponent<ECS::FoliageComponent>(_entity);
                if (guid == nullptr || *guid != _entity_guid || component == nullptr)
                    return {false, "scene_revision_conflict", "The original Foliage target is unavailable"};
                *component = undo ? _before : _after;
                scene->MarkDocumentEdited();
                return {true, {}, {}};
            }
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_lifetime;
            Guid _scene_guid = Guid::EmptyGuid();
            ECS::Entity _entity = ECS::kInvalidEntity;
            Guid _entity_guid = Guid::EmptyGuid();
            ECS::FoliageComponent _before;
            ECS::FoliageComponent _after;
        };
    }

    FoliageToolPanel::FoliageToolPanel() : DockWindow("Foliage", {330.0f, 680.0f})
    {
        BuildControls();
    }

    FoliageToolPanel::~FoliageToolPanel() = default;

    void FoliageToolPanel::BuildControls()
    {
        auto *surface = _content_root->AddChild<UI::Border>();
        surface->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        ApplyEditorSurface(surface);
        auto *scroll = surface->AddChild<UI::ScrollView>();
        scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
        auto *body = scroll->AddChild<UI::VerticalBox>();
        body->Name("Foliage.Authoring");
        body->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        body->SetPadding({12.0f, 8.0f, 12.0f, 10.0f});

        AddSectionTitle(body, "Target");
        _target_info = body->AddChild<EditorText>("Select a FoliageComponent entity or create one.");
        _target_info->Name("Foliage.Target");
        _target_info->SetAutoWrap(true);
        StyleEditorText(_target_info, true);
        _target_info->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin({0.0f, 2.0f, 0.0f, 4.0f});
        auto *target_actions = FoliageActionRow(body);
        FoliageButton(target_actions, "Foliage.UseSelected", "Use Selected", [this]() { SelectFoliageTargetFromSelection(); });
        FoliageButton(target_actions, "Foliage.Create", "Create Foliage", [this]() { CreateFoliageTarget(); });
        _brush_button = FoliageButton(target_actions, "Foliage.BrushToggle", "Brush: Off", [this]()
        {
            _session.SetBrushEnabled(!_session.BrushEnabled());
            UpdateBrushButton();
            Report(_session.BrushEnabled() ? "Foliage brush enabled: LMB paint, Shift erase, [ / ] radius, Esc exit" : "Foliage brush disabled");
        });
        _status = body->AddChild<EditorText>("Ready");
        _status->Name("Foliage.Status");
        _status->SetAutoWrap(true);
        StyleEditorText(_status, true);
        _status->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin({0.0f, 4.0f, 0.0f, 6.0f});

        AddSectionTitle(body, "Brush");
        _mode_dropdown = AddDropdownRow(body, "Mode", {"Paint", "Erase", "Density"});
        _mode_dropdown->Name("Foliage.BrushMode");
        _mode_dropdown->SetSelectedIndex(0, false);
        _mode_dropdown->_on_selected_changed += [this](i32 index)
        {
            if (_updating_ui || index < 0 || index > 2)
                return;
            _session.Settings()._mode = static_cast<EFoliageBrushMode>(index);
        };
        AddFloatSliderRow(body, "Radius (m)", 0.25f, 32.0f, _session.Settings()._radius, [this](f32 value)
        {
            if (!_updating_ui)
                _session.Settings()._radius = value;
        })->Name("Foliage.BrushRadius");
        AddFloatSliderRow(body, "Density (/m2)", 0.05f, 64.0f, _session.Settings()._density, [this](f32 value)
        {
            if (!_updating_ui)
                _session.Settings()._density = value;
        })->Name("Foliage.BrushDensity");
        AddFloatSliderRow(body, "Hardness", 0.0f, 1.0f, _session.Settings()._hardness, [this](f32 value)
        {
            if (!_updating_ui)
                _session.Settings()._hardness = value;
        })->Name("Foliage.BrushHardness");
        AddFloatSliderRow(body, "Strength", 0.0f, 1.0f, _session.Settings()._strength, [this](f32 value)
        {
            if (!_updating_ui)
                _session.Settings()._strength = value;
        })->Name("Foliage.BrushStrength");
        _erase_all_layers = AddCheckBoxRow(body, "Erase All Layers", false);
        _erase_all_layers->Name("Foliage.EraseAllLayers");
        _erase_all_layers->_on_click += [this](bool value)
        {
            _session.Settings()._erase_all_layers = value;
        };

        AddSectionTitle(body, "Layers");
        _layer_dropdown = AddDropdownRow(body, "Active Layer", {});
        _layer_dropdown->Name("Foliage.Layer");
        _layer_dropdown->_on_selected_changed += [this](i32 index)
        {
            if (_updating_ui || index < 0)
                return;
            _session.Settings()._layer_index = static_cast<u32>(index);
            RefreshLayerEditors();
        };
        _layer_info = body->AddChild<EditorText>("No foliage target");
        _layer_info->Name("Foliage.LayerInfo");
        _layer_info->SetAutoWrap(true);
        StyleEditorText(_layer_info, true);
        _layer_info->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin({0.0f, 2.0f, 0.0f, 4.0f});
        _layer_cast_shadow = AddCheckBoxRow(body, "Layer Cast Shadow", false);
        _layer_cast_shadow->Name("Foliage.LayerCastShadow");
        _layer_cast_shadow->_on_click += [this](bool value)
        {
            if (_updating_ui)
                return;
            auto *scene = SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return;
            const auto entity = scene->FindEntity(_target_entity_guid);
            auto *component = scene->IsValidEntity(entity) ? scene->GetRegister().GetComponent<ECS::FoliageComponent>(entity) : nullptr;
            if (component == nullptr || _session.Settings()._layer_index >= component->_layers.size())
                return;
            component->_layers[_session.Settings()._layer_index]._cast_shadow = value;
            component->MarkDirty();
            scene->MarkDocumentEdited();
            RefreshTarget(true);
        };
        _layer_cull_input = AddFloatInputRow(body, "Cull Distance", "100", [this](f32 value)
        {
            if (_updating_ui || !std::isfinite(value) || value <= 0.0f)
                return;
            auto *scene = SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return;
            const auto entity = scene->FindEntity(_target_entity_guid);
            auto *component = scene->IsValidEntity(entity) ? scene->GetRegister().GetComponent<ECS::FoliageComponent>(entity) : nullptr;
            if (component == nullptr || _session.Settings()._layer_index >= component->_layers.size())
                return;
            component->_layers[_session.Settings()._layer_index]._cull_distance = value;
            component->MarkDirty();
            scene->MarkDocumentEdited();
        });
        _layer_cull_input->Name("Foliage.LayerCullDistance");
        _layer_fade_input = AddFloatInputRow(body, "Fade Range", "15", [this](f32 value)
        {
            if (_updating_ui || !std::isfinite(value) || value < 0.0f)
                return;
            auto *scene = SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return;
            const auto entity = scene->FindEntity(_target_entity_guid);
            auto *component = scene->IsValidEntity(entity) ? scene->GetRegister().GetComponent<ECS::FoliageComponent>(entity) : nullptr;
            if (component == nullptr || _session.Settings()._layer_index >= component->_layers.size())
                return;
            component->_layers[_session.Settings()._layer_index]._fade_range = value;
            component->MarkDirty();
            scene->MarkDocumentEdited();
        });
        _layer_fade_input->Name("Foliage.LayerFadeRange");

        AddSectionTitle(body, "Brush Filter");
        AddFloatInputRow(body, "Min Distance", "0", [this](f32 value) { _session.Settings()._filter._min_distance = std::max(0.0f, value); })
            ->Name("Foliage.Filter.MinDistance");
        AddFloatInputRow(body, "Min Height", "-10000", [this](f32 value) { _session.Settings()._filter._min_height = value; })
            ->Name("Foliage.Filter.MinHeight");
        AddFloatInputRow(body, "Max Height", "10000", [this](f32 value) { _session.Settings()._filter._max_height = value; })
            ->Name("Foliage.Filter.MaxHeight");
        AddFloatInputRow(body, "Min Slope (deg)", "0", [this](f32 value) { _session.Settings()._filter._min_slope_deg = value; })
            ->Name("Foliage.Filter.MinSlope");
        AddFloatInputRow(body, "Max Slope (deg)", "90", [this](f32 value) { _session.Settings()._filter._max_slope_deg = value; })
            ->Name("Foliage.Filter.MaxSlope");
        AddFloatSliderRow(body, "Normal Align", 0.0f, 1.0f, _session.Settings()._filter._normal_align, [this](f32 value)
        {
            if (!_updating_ui)
                _session.Settings()._filter._normal_align = std::clamp(value, 0.0f, 1.0f);
        })->Name("Foliage.Filter.NormalAlign");
        AddFloatInputRow(body, "Scale Min", "1", [this](f32 value)
        {
            _session.Settings()._filter._scale_range.x = std::max(0.001f, value);
            if (_session.Settings()._filter._scale_range.y < _session.Settings()._filter._scale_range.x)
                _session.Settings()._filter._scale_range.y = _session.Settings()._filter._scale_range.x;
        })->Name("Foliage.Filter.ScaleMin");
        AddFloatInputRow(body, "Scale Max", "1", [this](f32 value)
        {
            _session.Settings()._filter._scale_range.y = std::max(_session.Settings()._filter._scale_range.x, value);
        })->Name("Foliage.Filter.ScaleMax");
        AddFloatInputRow(body, "Tilt Max (deg)", "0", [this](f32 value) { _session.Settings()._filter._tilt_max_deg = std::max(0.0f, value); })
            ->Name("Foliage.Filter.TiltMax");
        AddFloatInputRow(body, "Yaw Min (deg)", "0", [this](f32 value) { _session.Settings()._filter._yaw_range_deg.x = value; })
            ->Name("Foliage.Filter.YawMin");
        AddFloatInputRow(body, "Yaw Max (deg)", "360", [this](f32 value) { _session.Settings()._filter._yaw_range_deg.y = value; })
            ->Name("Foliage.Filter.YawMax");
        auto *terrain_layer_filter = AddCheckBoxRow(body, "Filter Terrain Layer", false);
        terrain_layer_filter->Name("Foliage.Filter.TerrainLayer");
        terrain_layer_filter->_on_click += [this](bool value) { _session.Settings()._filter._filter_terrain_layer = value; };
        AddFloatInputRow(body, "Terrain Layer Index", "0", [this](f32 value)
        {
            _session.Settings()._filter._terrain_layer_index = static_cast<u32>(std::max(0.0f, std::round(value)));
        })->Name("Foliage.Filter.TerrainLayerIndex");

        AddSectionTitle(body, "Terrain Scatter Bake");
        _scatter_recipe_input = AddTextInputRow(body, "Recipe ID", "ui_scatter", [this](const String &text)
        {
            if (!_updating_ui)
                _session.Settings()._seed = static_cast<u32>(HashRecipeText(text));
        });
        _scatter_recipe_input->Name("Foliage.Scatter.Recipe");
        _scatter_density_input = AddFloatInputRow(body, "Density (/m2)", "0.05", [](f32) {});
        _scatter_density_input->Name("Foliage.Scatter.Density");
        _scatter_distance_input = AddFloatInputRow(body, "Min Distance", "1.0", [](f32) {});
        _scatter_distance_input->Name("Foliage.Scatter.MinDistance");
        _scatter_max_input = AddFloatInputRow(body, "Max Instances", "4096", [](f32) {});
        _scatter_max_input->Name("Foliage.Scatter.MaxInstances");
        _scatter_slope_input = AddFloatInputRow(body, "Max Slope (deg)", "35", [](f32) {});
        _scatter_slope_input->Name("Foliage.Scatter.MaxSlope");
        FoliageButton(body, "Foliage.Scatter.Bake", "Bake Scatter To Terrain", [this]() { ApplyScatterBake(); });
        RefreshLayerEditors();
    }

    void FoliageToolPanel::Update(f32 dt)
    {
        DockWindow::Update(dt);
        _refresh_timer += dt;
        if (_refresh_timer >= 0.15f)
        {
            _refresh_timer = 0.0f;
            RefreshTarget(false);
        }
        UpdateBrushButton();
    }

    void FoliageToolPanel::UpdateBrushButton()
    {
        if (_brush_button != nullptr)
            _brush_button->SetText(_session.BrushEnabled() ? "Brush: On" : "Brush: Off", false);
    }

    void FoliageToolPanel::Report(const String &message)
    {
        if (_status != nullptr)
            _status->SetText(message, false);
    }

    void FoliageToolPanel::SelectFoliageTargetFromSelection()
    {
        auto *scene = SceneMgr::Get().ActiveScene();
        if (scene == nullptr)
            return;
        for (const ECS::Entity entity : Selection::SelectedEntities())
        {
            if (scene->IsValidEntity(entity) && scene->GetRegister().GetComponent<ECS::FoliageComponent>(entity) != nullptr)
            {
                _target_entity_guid = scene->GetEntityGuid(entity);
                _target_scene_id = scene->ID();
                RefreshTarget(true);
                Report("Foliage target bound to selected entity");
                return;
            }
        }
        Report("Select an entity with a FoliageComponent");
    }

    void FoliageToolPanel::CreateFoliageTarget()
    {
        auto *scene = SceneMgr::Get().ActiveScene();
        if (scene == nullptr)
            return;
        ECS::Entity entity = Selection::FirstEntity();
        if (!scene->IsValidEntity(entity) || scene->GetRegister().GetComponent<ECS::FoliageComponent>(entity) != nullptr)
        {
            for (const ECS::Entity selected : Selection::SelectedEntities())
            {
                if (scene->IsValidEntity(selected) && scene->GetRegister().GetComponent<ECS::FoliageComponent>(selected) == nullptr)
                {
                    entity = selected;
                    break;
                }
            }
        }
        if (!scene->IsValidEntity(entity) || scene->GetRegister().GetComponent<ECS::FoliageComponent>(entity) != nullptr)
        {
            entity = scene->AddObject("Foliage");
            scene->MarkStructureChanged();
        }
        if (scene->GetRegister().GetComponent<ECS::FoliageComponent>(entity) == nullptr)
            scene->GetRegister().AddComponent<ECS::FoliageComponent>(entity);
        scene->MarkDocumentEdited();
        Selection::SetSelection(entity);
        _target_entity_guid = scene->GetEntityGuid(entity);
        _target_scene_id = scene->ID();
        RefreshTarget(true);
        Report("FoliageComponent target created; add layers via Inspector or Scatter bake");
    }

    void FoliageToolPanel::RefreshLayerEditors()
    {
        if (_updating_ui)
            return;
        auto *scene = SceneMgr::Get().ActiveScene();
        const auto entity = scene != nullptr ? scene->FindEntity(_target_entity_guid) : ECS::kInvalidEntity;
        auto *component = scene != nullptr && scene->IsValidEntity(entity)
            ? scene->GetRegister().GetComponent<ECS::FoliageComponent>(entity) : nullptr;
        if (component == nullptr || component->_layers.empty() ||
            _session.Settings()._layer_index >= component->_layers.size())
            return;
        const auto &layer = component->_layers[_session.Settings()._layer_index];
        if (_layer_cast_shadow != nullptr)
            _layer_cast_shadow->SetChecked(layer._cast_shadow);
        if (_layer_cull_input != nullptr)
            _layer_cull_input->SetContent(std::format("{:.1f}", layer._cull_distance), false);
        if (_layer_fade_input != nullptr)
            _layer_fade_input->SetContent(std::format("{:.1f}", layer._fade_range), false);
    }

    void FoliageToolPanel::RefreshTarget(bool force)
    {
        auto *scene = SceneMgr::Get().ActiveScene();
        if (scene == nullptr)
        {
            if (force || _target_scene_id != kInvalidObjectId)
            {
                _target_scene_id = kInvalidObjectId;
                _target_entity_guid = Guid::EmptyGuid();
                _target_info->SetText("No active scene", false);
                _layer_signature.clear();
                _layer_dropdown->SetItems({});
            }
            return;
        }
        ECS::Entity target = ECS::kInvalidEntity;
        for (const ECS::Entity selected : Selection::SelectedEntities())
        {
            if (scene->IsValidEntity(selected) && scene->GetRegister().GetComponent<ECS::FoliageComponent>(selected) != nullptr)
            {
                target = selected;
                break;
            }
        }
        if (target == ECS::kInvalidEntity && _target_scene_id == scene->ID() && !_target_entity_guid.IsEmpty())
        {
            const auto previous = scene->FindEntity(_target_entity_guid);
            if (scene->IsValidEntity(previous) && scene->GetRegister().GetComponent<ECS::FoliageComponent>(previous) != nullptr)
                target = previous;
        }
        auto *component = target != ECS::kInvalidEntity ? scene->GetRegister().GetComponent<ECS::FoliageComponent>(target) : nullptr;
        if (component == nullptr)
        {
            if (force || _target_scene_id != scene->ID() || !_target_entity_guid.IsEmpty())
            {
                _target_scene_id = scene->ID();
                _target_entity_guid = Guid::EmptyGuid();
                _target_info->SetText("Select a FoliageComponent entity or click Create Foliage.", false);
                _layer_signature.clear();
                _layer_dropdown->SetItems({});
                _layer_info->SetText("No foliage target", false);
            }
            return;
        }
        const Guid entity_guid = scene->GetEntityGuid(target);
        const u64 revision = component->_revision;
        String signature = std::format("{}:{}:{}", entity_guid.ToString(), component->_layers.size(), revision);
        for (const auto &layer : component->_layers)
        {
            signature += std::format("|{}:{}:{}:{}:{}:{}", layer._mesh.GetGuid().ToString(), layer._material.GetGuid().ToString(),
                                     layer._submesh_index, layer._cull_distance, layer._fade_range, layer._cast_shadow ? 1 : 0);
        }
        if (!force && signature == _layer_signature && _target_entity_guid == entity_guid)
            return;
        _layer_signature = signature;
        _target_scene_id = scene->ID();
        _target_entity_guid = entity_guid;
        String name = entity_guid.ToString();
        if (const auto *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(target); tag != nullptr && !tag->_name.empty())
            name = tag->_name;
        _target_info->SetText(std::format("{} ({})\n{} layers | {} chunks | {} instances | {} recipes", name, entity_guid.ToString().substr(0, 8),
                                          component->_layers.size(), component->_chunks.size(), component->_instances.size(),
                                          component->_baked_recipes.size()), false);
        _updating_ui = true;
        Vector<String> layer_items;
        layer_items.reserve(component->_layers.size());
        for (u32 index = 0u; index < component->_layers.size(); ++index)
        {
            const auto &layer = component->_layers[index];
            String mesh_name = "missing mesh";
            if (const auto mesh = layer._mesh.ResolveMutableSnapshot(); mesh != nullptr)
                mesh_name = mesh->Name();
            String material_name = "missing material";
            if (const auto material = layer._material.ResolveMutableSnapshot(); material != nullptr)
                material_name = material->Name();
            layer_items.push_back(std::format("Layer {} - {} / {}", index, mesh_name, material_name));
        }
        if (layer_items.empty())
            layer_items.push_back("No layers");
        _layer_dropdown->SetItems(layer_items);
        _session.Settings()._layer_index = std::min(_session.Settings()._layer_index, static_cast<u32>(std::max<size_t>(1u, component->_layers.size()) - 1u));
        _layer_dropdown->SetSelectedIndex(static_cast<i32>(_session.Settings()._layer_index), false);
        if (!component->_layers.empty() && _session.Settings()._layer_index < component->_layers.size())
        {
            const auto &layer = component->_layers[_session.Settings()._layer_index];
            _layer_info->SetText(std::format("Cull {:.1f}m | Fade {:.1f}m | Shadow {} | Submesh {}", layer._cull_distance,
                                             layer._fade_range, layer._cast_shadow ? "On" : "Off", layer._submesh_index), false);
        }
        else
            _layer_info->SetText("No layers; add one via Terrain Scatter bake or Inspector", false);
        _updating_ui = false;
        RefreshLayerEditors();
    }

    void FoliageToolPanel::ApplyScatterBake()
    {
        auto *scene = SceneMgr::Get().ActiveScene();
        if (scene == nullptr)
        {
            Report("No active scene");
            return;
        }
        const auto target = scene->FindEntity(_target_entity_guid);
        auto *component = scene->IsValidEntity(target) ? scene->GetRegister().GetComponent<ECS::FoliageComponent>(target) : nullptr;
        if (component == nullptr || component->_layers.empty())
        {
            Report("Select a FoliageComponent with at least one layer");
            return;
        }
        if (_session.Settings()._layer_index >= component->_layers.size())
        {
            Report("Active foliage layer is invalid");
            return;
        }
        const auto &layer = component->_layers[_session.Settings()._layer_index];
        const auto mesh = layer._mesh.ResolveMutableSnapshot();
        if (mesh == nullptr || mesh->BoundBox().empty() || layer._mesh.GetGuid().IsEmpty())
        {
            Report("Active foliage layer needs a resolvable mesh to derive scatter bounds");
            return;
        }
        ECS::Entity terrain_entity = ECS::kInvalidEntity;
        for (const ECS::Entity selected : Selection::SelectedEntities())
        {
            if (scene->IsValidEntity(selected) && scene->GetRegister().GetComponent<ECS::TerrainComponent>(selected) != nullptr)
            {
                terrain_entity = selected;
                break;
            }
        }
        if (terrain_entity == ECS::kInvalidEntity)
        {
            const auto &terrains = scene->GetRegister().View<ECS::TerrainComponent>();
            if (!terrains.empty())
                terrain_entity = scene->GetRegister().GetEntity<ECS::TerrainComponent>(0u);
        }
        auto *terrain_component = scene->IsValidEntity(terrain_entity)
            ? scene->GetRegister().GetComponent<ECS::TerrainComponent>(terrain_entity) : nullptr;
        const auto terrain = terrain_component != nullptr ? terrain_component->_terrain.Resolve() : nullptr;
        if (terrain == nullptr || terrain->GetData()._heights.empty())
        {
            Report("No live Terrain instance available for scatter bake");
            return;
        }
        Math::Vector3f translation;
        if (!ResolveTerrainTranslation(*scene, terrain_entity, translation))
        {
            Report("Terrain instance transform is not translation-only");
            return;
        }
        String recipe_id = _scatter_recipe_input != nullptr ? StringUtils::Trim(_scatter_recipe_input->GetContent()) : String("ui_scatter");
        if (recipe_id.empty() || recipe_id.size() > 96u)
        {
            Report("Recipe ID must be 1..96 characters");
            return;
        }
        for (const auto ch : recipe_id)
        {
            const bool valid = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
            if (!valid)
            {
                Report("Recipe ID accepts ASCII letters, numbers, underscore and hyphen only");
                return;
            }
        }
        f32 density = 0.05f, min_distance = 1.0f, max_instances_f = 4096.0f, max_slope = 35.0f;
        ParsePanelFloat(_scatter_density_input, density);
        ParsePanelFloat(_scatter_distance_input, min_distance);
        ParsePanelFloat(_scatter_max_input, max_instances_f);
        ParsePanelFloat(_scatter_slope_input, max_slope);
        density = std::clamp(density, 0.0f, 1000.0f);
        min_distance = std::clamp(min_distance, 0.0f, 32768.0f);
        max_slope = std::clamp(max_slope, 0.0f, 90.0f);
        const u32 max_instances = static_cast<u32>(std::clamp(max_instances_f, 1.0f, 250000.0f));
        ScatterParams params{};
        params._recipe_id = recipe_id;
        params._seed = _session.Settings()._seed;
        params._region._kind = ETerrainRegion::kAll;
        ScatterSource source{};
        source._prefab_guid = layer._mesh.GetGuid();
        source._weight = 1.0f;
        const AABB box = mesh->GetBoundBox(0);
        source._bounds_min = box._min;
        source._bounds_max = box._max;
        params._sources.push_back(source);
        params._density = density;
        params._min_distance = min_distance;
        params._max_instances = max_instances;
        params._candidate_budget = std::min<u32>(1000000u, std::max<u32>(1u, static_cast<u32>(std::ceil(terrain->GetData()._size.x * terrain->GetData()._size.y * density * 2.0f))));
        params._max_slope_deg = max_slope;
        params._scale_min = _session.Settings()._filter._scale_range.x;
        params._scale_max = std::max(params._scale_min, _session.Settings()._filter._scale_range.y);
        params._allow_large_batch = true;
        ScatterResult result;
        String error;
        if (!GenerateTerrainScatter(terrain->GetData(), translation, params, result, &error))
        {
            Report("Scatter failed: " + error);
            return;
        }
        Vector<ECS::FoliagePlacementInput> placements;
        placements.reserve(result._placements.size());
        for (const auto &placement : result._placements)
        {
            ECS::FoliagePlacementInput input{};
            input._layer_index = 0u;
            input._position = placement._position;
            input._scale = placement._scale;
            ExtractScatterYawTilt(placement._rotation, input._yaw_rad, input._tilt_rad);
            input._seed = static_cast<f32>(((placement._stable_id >> 8u) ^ (placement._stable_id >> 32u)) & 0xffu) / 255.0f;
            input._tint = {1.0f, 1.0f, 1.0f, 1.0f};
            placements.push_back(input);
        }
        const u64 config_hash = HashRecipeText(std::format("{}:{}:{}:{}:{}:{}:{}", recipe_id, params._seed, density, min_distance,
                                                          max_instances, max_slope, layer._mesh.GetGuid().ToString()));
        ECS::FoliageComponent before = *component;
        ECS::FoliageComponent after = before;
        Vector<ECS::FoliageLayerDesc> bake_layers;
        bake_layers.push_back(layer);
        if (!BakeFoliageScatterRecipe(after, bake_layers, placements, recipe_id, config_hash, result._placement_hash, 250000u, &error))
        {
            Report("Bake failed: " + error);
            return;
        }
        const auto command_result = EditorCommandManager::Get().ExecuteCommand(
            MakeScope<FoliageBakePanelCommand>(*scene, target, std::move(before), std::move(after)));
        if (!command_result._success)
        {
            Report("Bake failed: " + command_result._message);
            return;
        }
        RefreshTarget(true);
        Report(std::format("Baked {} instances into recipe '{}' ({} chunks)", placements.size(), recipe_id, component->_chunks.size()));
    }
}
