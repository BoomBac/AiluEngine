#pragma once
#include "Inspector/ComponentEditCommand.h"
#include "Scene/CloudStructureCurves.h"
#include "Scene/Components/EnvironmentComponents.h"
#include <chrono>

namespace Ailu::Editor
{
    // One user gesture: keep a runtime-only draft, commit one history entry on release.
    // Scene View owns the drag; Inspector may enable or disable the stored override.
    class CloudCurveGesture
    {
    public:
        using Environment = ECS::EnvironmentComponent;
        using Grid = ECS::CloudStructureCurves::Grid;
        static Grid EditingGrid(std::string_view payload, u32 region)
        {
            Grid grid{};
            const auto encoded = ECS::CloudStructureCurves::RegionCurves(payload)[region];
            if (encoded.starts_with("CS0:"))
            {
                String enabled(encoded);
                enabled[2] = '1';
                ECS::CloudStructureCurves::Decode(enabled, grid);
            }
            else
            {
                ECS::CloudStructureCurves::Decode(encoded, grid);
            }
            return grid;
        }

        static bool Save(SceneManagement::Scene &scene, ECS::Entity entity, String value)
        {
            auto *env = scene.GetRegister().GetComponent<Environment>(entity);
            const auto *id = scene.FindEntityGuid(entity);
            if (!env || !id || id->IsEmpty() || env->_cloud_structure_curves == value)
                return false;
            const auto before = env->_cloud_structure_curves;
            auto restore = [](SceneManagement::Scene &s, ECS::Entity e, const std::any &data)
            {
                auto *target = s.GetRegister().GetComponent<Environment>(e);
                const auto *v = std::any_cast<String>(&data);
                if (!target || !v)
                    return false;
                target->_cloud_structure_curve_preview.clear();
                target->_cloud_structure_curves = *v;
                return true;
            };
            env->_cloud_structure_curves = value;
            if (!EditorCommandManager::Get().ExecuteCommand(MakeScope<ComponentStateCommand>(
                    scene.LifetimeReference(), *id, "Edit Cloud Structure", restore, before, value))._success)
            {
                env->_cloud_structure_curves = before;
                return false;
            }
            scene.MarkEdited();
            return true;
        }

        ~CloudCurveGesture() { Finish(false); }

        bool Begin(SceneManagement::Scene &scene, ECS::Entity entity, u32 region)
        {
            Finish(false);
            auto *env = scene.GetRegister().GetComponent<Environment>(entity);
            const auto *id = scene.FindEntityGuid(entity);
            if (!env || !id || id->IsEmpty() || !env->_cloud_structure_curve_preview.empty() ||
                region >= std::min(env->_clouds._region_count, ECS::EnvironmentCloudSettings::kMaxRegions))
                return false;
            _region = region;
            _grid = EditingGrid(env->_cloud_structure_curves, region);
            _start = ECS::CloudStructureCurves::Encode(_grid);
            _scene = scene.LifetimeReference();
            _guid = *id;
            _before = env->_cloud_structure_curves;
            _active = true;
            _last = {};
            return true;
        }

        bool Active() const { return _active; }
        Grid &Draft() { return _grid; }
        void Preview()
        {
            using namespace std::chrono;
            const auto now = steady_clock::now();
            if (now - _last < milliseconds(80))
                return;
            const auto s = _scene.lock();
            auto *env = s ? Resolve(s->_scene) : nullptr;
            if (!env || env->_cloud_structure_curves != _before ||
                env->_cloud_structure_curve_preview != _owned)
            {
                Finish(false);
                return;
            }
            _last = now;
            auto draft = ECS::CloudStructureCurves::Encode(_grid);
            // Merely selecting a handle must not activate a previously disabled structure.
            _owned = draft == _start ? String{} : ECS::CloudStructureCurves::WithRegionCurve(_before, _region, draft);
            env->_cloud_structure_curve_preview = _owned;
        }

        void Finish(bool commit)
        {
            if (!_active)
                return;
            _active = false;
            if (const auto s = _scene.lock())
                if (auto *env = Resolve(s->_scene))
                {
                    const bool owned = env->_cloud_structure_curve_preview == _owned;
                    if (owned)
                        env->_cloud_structure_curve_preview.clear();
                    if (commit && owned && env->_cloud_structure_curves == _before &&
                        env->_cloud_structure_selected_region == _region && _region < env->_clouds._region_count)
                    {
                        auto draft = ECS::CloudStructureCurves::Encode(_grid);
                        if (draft != _start)
                            Save(*s->_scene, s->_scene->FindEntity(_guid), ECS::CloudStructureCurves::WithRegionCurve(_before, _region, draft));
                    }
                }
            _owned.clear();
        }

    private:
        Environment *Resolve(SceneManagement::Scene *scene) const
        {
            if (!scene)
                return nullptr;
            const auto e = scene->FindEntity(_guid);
            return scene->IsValidEntity(e) && !scene->IsEntityPendingDelete(e) ?
                scene->GetRegister().GetComponent<Environment>(e) : nullptr;
        }
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene;
        Guid _guid = Guid::EmptyGuid();
        Grid _grid{};
        u32 _region = 0u;
        String _before, _start, _owned;
        bool _active = false;
        std::chrono::steady_clock::time_point _last;
    };
}
