#pragma once

#include "Framework/Core/Types.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Vector.hpp"
#include "Scene/Components/FoliageComponents.h"
#include "Scene/FoliageAuthoring.h"
#include <map>
#include <memory>

namespace Ailu
{
    namespace SceneManagement
    {
        class Scene;
    }

    namespace Editor
    {
        class FoliageStrokeCommand;

        enum class EFoliageBrushMode : u32
        {
            kPaint = 0,
            kErase = 1,
            kDensity = 2
        };

        struct FoliageBrushSettings
        {
            EFoliageBrushMode _mode = EFoliageBrushMode::kPaint;
            f32 _radius = 4.0f;
            f32 _density = 4.0f; // Target instances per square meter for Paint/Density.
            f32 _hardness = 0.6f;
            f32 _strength = 1.0f;
            u32 _layer_index = 0u;
            bool _erase_all_layers = false;
            u32 _seed = 0u;
            FoliageBrushFilter _filter{};
            bool _enabled = false;
        };

        // Editor-side stroke state machine. It owns only brush UI state, touched-chunk diff snapshots and
        // Undo command packaging; all spatial editing algorithms live in Engine FoliageAuthoring.
        class FoliagePaintSession final
        {
        public:
            FoliagePaintSession() = default;
            ~FoliagePaintSession() = default;

            FoliageBrushSettings &Settings() { return _settings; }
            const FoliageBrushSettings &Settings() const { return _settings; }
            bool BrushEnabled() const { return _settings._enabled; }
            void SetBrushEnabled(bool enabled) { _settings._enabled = enabled; }

            bool IsStrokeActive() const { return _stroke_active; }
            bool HasChanges() const { return !_changed_keys.empty(); }
            u32 SampleCount() const { return _sample_count; }
            u32 TouchedChunkCount() const { return static_cast<u32>(_touched_keys.size()); }
            const String &LastMessage() const { return _last_message; }

            bool BeginStroke(SceneManagement::Scene &scene, ECS::Entity entity, Math::Vector3f center_ws, Math::Vector3f normal_ws);
            bool ApplySample(SceneManagement::Scene &scene, Math::Vector3f center_ws, Math::Vector3f normal_ws, bool erase_override = false);
            // Commits a FoliageStrokeCommand. When submit_to_manager is true and g_pCommandMgr exists the
            // command is executed/pushed there and nullptr is returned; otherwise ownership returns to the caller.
            std::unique_ptr<FoliageStrokeCommand> EndStroke(SceneManagement::Scene &scene, bool submit_to_manager = true);
            void CancelStroke(SceneManagement::Scene &scene);

            u64 BeforeRevision() const { return _before_revision; }
            u64 LastCommittedRevision() const { return _last_committed_revision; }

        private:
            bool ResolveTarget(SceneManagement::Scene &scene, ECS::Entity &entity, ECS::FoliageComponent *&component) const;
            void CaptureChunkRange(const ECS::FoliageComponent &component, Math::Vector3f center_ws, f32 radius,
                                   i32 layer_index, std::map<FoliageChunkKey, FoliageChunkSnapshot> &target);
            void ResetStroke();

            FoliageBrushSettings _settings{};
            SceneManagement::Scene *_scene = nullptr;
            ECS::Entity _entity = ECS::kInvalidEntity;
            Guid _entity_guid = Guid::EmptyGuid();
            u64 _before_revision = 0u;
            u64 _last_committed_revision = 0u;
            u32 _sample_count = 0u;
            u32 _seed_sequence = 0u;
            bool _stroke_active = false;
            std::map<FoliageChunkKey, FoliageChunkSnapshot> _before;
            std::map<FoliageChunkKey, FoliageChunkSnapshot> _after;
            std::map<FoliageChunkKey, bool> _touched_keys;
            Vector<FoliageChunkKey> _changed_keys;
            String _last_message;
        };
    }
}
