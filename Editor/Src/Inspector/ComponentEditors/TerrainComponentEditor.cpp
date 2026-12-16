#include "Framework/Common/Log.h"
#include <optional>
#include "Inspector/ComponentEditors/TerrainComponentEditor.h"
#include "UI/ObjectAssetDropdown.h"
#include "Assets/AssetDatabase.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Automation/AutomationCommand.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "Dock/DockManager.h"
#include "Editors/TerrainAssetEditor.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Terrain/TerrainRenderer.h"
#include "Scene/Scene.h"
#include "Scene/Components/TerrainComponents.h"
#include "Framework/Math/Guid.h"
#include "Widgets/AssetBrowserOperations.h"
#include "Widgets/AssetEditorRegistry.h"
#include <set>
#include <cmath>

namespace Ailu::Editor
{
    namespace
    {
        bool SameTerrainConfiguration(const ECS::TerrainComponent &left, const ECS::TerrainComponent &right)
        {
            return left._terrain.GetGuid() == right._terrain.GetGuid() && left._lod_error == right._lod_error &&
                left._cast_shadow == right._cast_shadow && left._enable_collision == right._enable_collision && left._visible == right._visible;
        }

        class TerrainComponentEditCommand final : public IEditorCommand
        {
        public:
            TerrainComponentEditCommand(SceneManagement::Scene &scene, ECS::Entity entity, ECS::TerrainComponent before, ECS::TerrainComponent after)
                : _scene(std::dynamic_pointer_cast<SceneManagement::Scene>(scene.SharedFromThis())), _entity_guid(scene.GetEntityGuid(entity)),
                  _before(std::move(before)), _after(std::move(after)) {}
            StringView Name() const override { return "Terrain Component"; }
            EditorCommandResult Validate(EditorCommandContext &) override
            {
                const auto scene = _scene.lock();
                if (!scene || Application::Get()._is_playing_mode)
                    return {false, "terrain_context", "Terrain configuration is editable only in edit mode"};
                const auto entity = scene->FindEntity(_entity_guid);
                const auto *component = scene->IsValidEntity(entity) ? scene->GetRegister().GetComponent<ECS::TerrainComponent>(entity) : nullptr;
                return component && SameTerrainConfiguration(*component, _applied ? _after : _before)
                    ? EditorCommandResult{true, {}, {}} : EditorCommandResult{false, "terrain_conflict", "Terrain instance configuration changed"};
            }
            EditorCommandResult Execute(EditorCommandContext &) override { return Apply(false); }
            EditorCommandResult Undo(EditorCommandContext &) override { return Apply(true); }
        private:
            EditorCommandResult Apply(bool undo)
            {
                auto scene = _scene.lock();
                if (!scene || Application::Get()._is_playing_mode)
                    return {false, "terrain_context", "Terrain scene no longer editable"};
                const auto entity = scene->FindEntity(_entity_guid);
                auto *component = scene->IsValidEntity(entity) ? scene->GetRegister().GetComponent<ECS::TerrainComponent>(entity) : nullptr;
                if (!component || !SameTerrainConfiguration(*component, undo ? _after : _before))
                    return {false, "terrain_conflict", "Terrain instance configuration changed"};
                *component = undo ? _before : _after;
                scene->MarkEdited();
                _applied = !undo;
                return {true, {}, "Terrain configuration committed"};
            }
            Weak<SceneManagement::Scene> _scene;
            Guid _entity_guid;
            ECS::TerrainComponent _before;
            ECS::TerrainComponent _after;
            bool _applied = false;
        };

        void ChangeTerrain(const ComponentEditorContext &context, const std::function<void(ECS::TerrainComponent &)> &change)
        {
            if (!context._scene || (context._is_current && !context._is_current()) || Application::Get()._is_playing_mode)
                return;
            const auto *before = context.GetComponent<ECS::TerrainComponent>();
            if (!before)
                return;
            auto after = *before;
            change(after);
            if (SameTerrainConfiguration(*before, after))
                return;
            const auto result = EditorCommandManager::Get().ExecuteCommand(
                MakeScope<TerrainComponentEditCommand>(*context._scene, context._entity, *before, std::move(after)));
            if (!result._success)
                LOG_ERROR("Terrain component: {}", result._message);
            context.RequestRebuild();
        }
    }

    void TerrainComponentEditor::Build(ComponentEditorContext &context)
    {
        const auto *component = context.GetComponent<ECS::TerrainComponent>();
        if (!component || !context._content)
            return;
        _asset_guid = component->_terrain.GetGuid();
        auto *asset = AddObjectAssetDropdownRow(context._content, "Terrain Asset", TerrainAsset::StaticType(), _asset_guid);
        asset->Name("Terrain.Component.Asset");
        asset->_on_object_asset_selected += [context](const Guid &guid, const Ref<Object> &)
        {
            ChangeTerrain(context, [guid](ECS::TerrainComponent &terrain) { terrain._terrain.SetGuid(guid); });
        };
        _dimensions = AddInfoRow(context._content, "Size / Resolution", 120.0f);
        _dimensions->Name("Terrain.Component.Dimensions");
        _instances = AddInfoRow(context._content, "Shared Instances", 120.0f);
        _instances->Name("Terrain.Component.Shared");
        _status = context._content->AddChild<EditorText>();
        _status->Name("Terrain.Component.Derived");
        _status->SetAutoWrap(true);
        StyleEditorText(_status, true);
        _status->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).Margin({4, 4, 4, 4});
        AddFloatInputRow(context._content, "LOD Error", std::format("{}", component->_lod_error), [context](f32 value)
        {
            if (std::isfinite(value) && value > 0.0f)
                ChangeTerrain(context, [value](ECS::TerrainComponent &terrain) { terrain._lod_error = value; });
        });
        AddCheckBoxRow(context._content, "Collision", component->_enable_collision)->_on_click += [context](bool value)
        {
            ChangeTerrain(context, [value](ECS::TerrainComponent &terrain) { terrain._enable_collision = value; });
        };
        AddCheckBoxRow(context._content, "Cast Shadow", component->_cast_shadow)->_on_click += [context](bool value)
        {
            ChangeTerrain(context, [value](ECS::TerrainComponent &terrain) { terrain._cast_shadow = value; });
        };
        AddCheckBoxRow(context._content, "Visible", component->_visible)->_on_click += [context](bool value)
        {
            ChangeTerrain(context, [value](ECS::TerrainComponent &terrain) { terrain._visible = value; });
        };
        auto *lod = AddDropdownRow(context._content, "LOD Debug", {"Automatic", "LOD 0", "LOD 1", "LOD 2", "LOD 3", "LOD 4", "LOD 5", "LOD 6", "LOD 7"});
        lod->Name("Terrain.Component.LodDebug");
        lod->SetSelectedIndex(0, false);
        lod->_on_selected_changed += [](i32 value)
        {
            auto *renderer = Render::RenderPipeline::Get().GetRenderer();
            for (auto *feature : renderer->GetFeatures())
            {
                if (auto *terrain = dynamic_cast<Render::TerrainRenderer *>(feature))
                    terrain->SetFixedLodDebug(value - 1);
            }
        };
        auto *edit = AddButtonRow(context._content, "Authoring", "Edit Terrain");
        edit->Name("Terrain.Component.EditTerrain");
        edit->SetInteractiveEnabled(!_asset_guid.IsEmpty());
        edit->OnMouseClick() += [context](UI::UIEvent &event)
        {
            if (context._is_current && !context._is_current())
                return;
            if (const auto *terrain = context.GetComponent<ECS::TerrainComponent>())
            {
                const Guid guid = terrain->_terrain.GetGuid();
                if (AssetEditorRegistry::Get().Open(guid))
                {
                    auto *dock = DockManager::Get().FindDockWindow([&guid](DockWindow *window)
                    {
                        const auto *asset_editor = dynamic_cast<const AssetEditor *>(window);
                        return asset_editor != nullptr && asset_editor->GetAssetGuid() == guid;
                    });
                    auto *editor = dynamic_cast<TerrainAssetEditor *>(dock);
                    if (editor != nullptr && context._scene != nullptr)
                        editor->EnterEditMode(*context._scene, context._entity);
                }
            }
            event._is_handled = true;
        };
        auto *unique = AddButtonRow(context._content, "Shared Asset", "Make Unique");
        unique->Name("Terrain.Component.MakeUnique");
        unique->SetTooltip("Duplicates the asset using AssetBrowser copy, then rebinds this instance. Asset creation is not Undoable.");
        unique->SetInteractiveEnabled(!_asset_guid.IsEmpty());
        unique->OnMouseClick() += [context](UI::UIEvent &event)
        {
            if (!context._scene || (context._is_current && !context._is_current()) || Application::Get()._is_playing_mode)
                return;
            const auto *component = context.GetComponent<ECS::TerrainComponent>();
            const auto record = component ? AssetSystem::Get().Database().Find(component->_terrain.GetGuid()) : std::optional<AssetRecord>{};
            if (!record)
                return;
            AssetQuery query;
            query._type = TerrainAsset::StaticType();
            std::set<Guid> before;
            for (const auto &entry : AssetSystem::Get().Database().Query(query))
                before.insert(entry._guid);
            AssetBrowserOperations operations;
            const auto directory = std::filesystem::path(AssetSystem::GetResSysPath(record->_uri)).parent_path();
            if (!operations.CopyAssets({record->_guid}, directory))
            {
                LOG_ERROR("Terrain Make Unique: asset copy failed");
                return;
            }
            for (const auto &entry : AssetSystem::Get().Database().Query(query))
            {
                if (!before.contains(entry._guid))
                {
                    ChangeTerrain(context, [&entry](ECS::TerrainComponent &terrain) { terrain._terrain.SetGuid(entry._guid); });
                    break;
                }
            }
            event._is_handled = true;
        };
        ApplyEditorPropertyStyles(context._content);
        Refresh(context);
    }

    bool TerrainComponentEditor::NeedsRebuild(const ComponentEditorContext &context) const
    {
        const auto *component = context.GetComponent<ECS::TerrainComponent>();
        return component && component->_terrain.GetGuid() != _asset_guid;
    }

    void TerrainComponentEditor::Refresh(ComponentEditorContext &context)
    {
        const auto *component = context.GetComponent<ECS::TerrainComponent>();
        if (!component || !_dimensions)
            return;
        const bool editing = !Application::Get()._is_playing_mode;
        auto update_enabled = [&](auto &&self, UI::UIElement *element) -> void
        {
            if (dynamic_cast<UI::InputBlock *>(element) || dynamic_cast<UI::Dropdown *>(element) ||
                dynamic_cast<UI::CheckBox *>(element) || dynamic_cast<UI::Button *>(element))
            {
                const auto &name = element->Name();
                element->SetInteractiveEnabled(name == "Terrain.Component.EditTerrain" ? !_asset_guid.IsEmpty() :
                    editing && (name != "Terrain.Component.MakeUnique" || !_asset_guid.IsEmpty()));
            }
            for (const auto &child : element->GetChildren())
                self(self, child.get());
        };
        update_enabled(update_enabled, context._content);
        const auto terrain = component->_terrain.Resolve();
        const u64 revision = component->_terrain.Handle().GetRevision();
        if (terrain)
        {
            const auto &data = terrain->GetData();
            _dimensions->SetText(std::format("{:.0f} x {:.0f} m / {} x {}", data._size.x, data._size.y,
                data._height_resolution.x, data._height_resolution.y), false);
        }
        else
            _dimensions->SetText("Missing / unresolved asset", false);
        u32 shared = 0u;
        for (const auto &entry : context.Registry().View<ECS::TerrainComponent>())
            shared += !_asset_guid.IsEmpty() && entry._terrain.GetGuid() == _asset_guid;
        _instances->SetText(std::format("{}{}", shared, shared > 1u ? " - edits affect all" : ""), false);
        String render = "pending / not observed";
        auto *renderer = Render::RenderPipeline::Get().GetRenderer();
        for (auto *feature : renderer->GetFeatures())
        {
            if (auto *terrain_renderer = dynamic_cast<Render::TerrainRenderer *>(feature))
            {
                for (const auto &state : terrain_renderer->Statuses())
                {
                    if (state._scene_identity == context._scene->ID() && state._entity_identity == context._entity)
                        render = std::format("{} ready {} recorded {} epoch {}", TerrainDerivedStateName(state._state),
                            state._ready_revision, state._recorded_revision, state._instance_epoch);
                }
            }
        }
        String collision = component->_enable_collision ? "pending / not observed" : "not_required";
        if (auto *physics = context.Registry().GetSystem<ECS::Physics3DSystem>())
        {
            TerrainPhysicsStatus state;
            if (physics->ReadTerrainStatus(context._entity, state))
                collision = std::format("{} applied {} epoch {}", TerrainDerivedStateName(state._state), state._applied_revision, state._applied_epoch);
        }
        _status->SetText(std::format("CPU revision {}\nRender: {}\nCollision: {}", revision, render, collision), false);
    }
}
