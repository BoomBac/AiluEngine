#pragma once

#include "Render/RenderPipeline.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxSystem.h"

#include <atomic>

namespace Ailu::Editor
{
    enum class EVfxPreviewSeekState : u8
    {
        kIdle,
        kRunning,
        kCompleted,
        kFailed,
        kCancelled
    };

    struct VfxPreviewParameterOverride
    {
        Guid _parameter_id;
        String _value_json;
    };

    struct VfxPreviewSettings
    {
        u64 _seed = 0u;
        bool _use_seed_override = false;
        u16 _width = 512u;
        u16 _height = 512u;
        f32 _fixed_step = 1.0f / 60.0f;
        f32 _playback_speed = 1.0f;
        u32 _step_budget_per_update = 120u;
        f32 _max_seek_time = 30.0f;
        Vector3f _camera_position{0.0f, 0.0f, -8.0f};
        Vector3f _camera_target{0.0f, 0.0f, 0.0f};
        Vector3f _emitter_position{0.0f, 0.0f, 0.0f};
        Vector3f _emitter_velocity{0.0f, 0.0f, 0.0f};
        Vector3f _emitter_rotation_radians{0.0f, 0.0f, 0.0f};
        f32 _camera_fov = 60.0f;
        bool _camera_auto_fit = true;
        f32 _exposure_ev = 0.0f;
        Render::EAntiAliasing _anti_aliasing = Render::EAntiAliasing::kNone;
        Vector4f _background{0.035f, 0.035f, 0.045f, 1.0f};
        String _background_name = "dark";
        bool _ground = false;
        Vector<Guid> _isolate_emitter_ids;
        Vector<VfxPreviewParameterOverride> _parameter_overrides;
    };

    struct VfxPreviewStatus
    {
        Guid _asset_guid = Guid::EmptyGuid();
        u64 _generation = 0u;
        u64 _asset_revision = 0u;
        u64 _snapshot_revision = 0u;
        u64 _tick = 0u;
        u64 _render_generation = 0u;
        f64 _requested_time = 0.0;
        f64 _actual_time = 0.0;
        f32 _playback_speed = 1.0f;
        EVfxInstanceState _playback_state = EVfxInstanceState::kStopped;
        EVfxPreviewSeekState _seek_state = EVfxPreviewSeekState::kIdle;
        ECS::VfxRuntimeSnapshot _runtime;
        String _error;
        u32 _trigger_plan_count = 0u;
        u32 _trigger_plan_pending = 0u;
        u64 _next_trigger_tick = 0u;
        bool _stale = false;
        bool _render_pending = true;
    };

    class VfxPreview final
    {
    public:
        static Ref<VfxPreview> Create(const Guid &asset_guid, u64 asset_revision, Ref<const VfxAsset> asset, u64 snapshot_revision,
                                      const VfxPreviewSettings &settings, String &error);
        bool Update(f32 frame_delta, String &error);
        bool Seek(f64 requested_time, String &error);
        bool Play(String &error);
        bool Pause(String &error);
        bool Restart(String &error);
        bool Trigger(Guid event_id, String &error);
        bool Stop(bool clear, String &error);
        bool Step(String &error);
        bool SetCamera(const VfxPreviewSettings &settings, String &error);
        bool SetFilter(Vector<Guid> emitter_ids, String &error);
        bool SetParameter(Guid parameter_id, StringView value_json, String &error);
        bool ClearParameter(Guid parameter_id, String &error);
        void CancelSeek();
        void MarkStale() { _status._stale = true; }
        u64 SubmitRender(Render::RenderPipeline &pipeline, Render::CaptureGraphCompletion completion = {});
        VfxPreviewStatus GetStatus() const;
        const VfxPreviewSettings &GetSettings() const { return _settings; }
        Vector3f GetActualCameraPosition() const { return _actual_camera_position; }
        Vector3f GetActualCameraTarget() const { return _actual_camera_target; }
        u64 GetEffectiveSeed() const { return _settings._seed; }
        const Vector<ECS::VfxPinnedAssetSnapshot> &GetPinnedAssets() const { return _pinned_assets; }
        bool ArePinnedAssetsCurrent() const;
        bool Observe(VfxParticleObservation &out_observation, String &error, u64 instance_serial = 0u) const;
        bool CopySamples(const Guid &emitter_id, u32 max_samples, Vector<VfxParticleSample> &out_samples, String &error, u64 instance_serial = 0u) const;
        Render::RenderTexture *GetRenderTexture() const { return _render_target.get(); }
        Ref<const SceneManagement::Scene> GetScene() const { return _scene; }
        Render::Camera *GetCamera() const { return _camera.get(); }
        u64 GetGeneration() const { return _generation; }
        bool IsGenerationCurrent(u64 generation) const { return !_closed && _generation == generation; }
        void Close();

    private:
        struct ScheduledTrigger
        {
            Guid _event_id;
            u64 _tick = 0u;
            bool _delivered = false;
        };
        VfxPreview() = default;
        bool AdvanceSteps(u32 steps, String &error);
        f32 EstimateCompositionRadius(const VfxPreviewSettings &settings) const;
        bool Inspect(String &error);
        bool ConfigureCamera(const VfxPreviewSettings &settings, String &error, bool invalidate_capture);
        Ref<const VfxAsset> _asset;
        Vector<ECS::VfxPinnedAssetSnapshot> _pinned_assets;
        Vector<ScheduledTrigger> _trigger_plan;
        Ref<SceneManagement::Scene> _scene;
        Ref<Render::RenderTexture> _render_target;
        Scope<Render::Camera> _camera;
        Vector3f _actual_camera_position = Vector3f::kZero;
        Vector3f _actual_camera_target = Vector3f::kZero;
        VfxPreviewSettings _settings;
        ECS::Entity _effect_entity = ECS::kInvalidEntity;
        VfxPreviewStatus _status;
        u64 _generation = 1u;
        std::shared_ptr<std::atomic<u64>> _generation_token = std::make_shared<std::atomic<u64>>(1u);
        std::shared_ptr<std::atomic<u64>> _render_ready_token = std::make_shared<std::atomic<u64>>(0u);
        bool _closed = false;
        bool _parameter_camera_dirty = false;
        f64 _playback_accumulator = 0.0;
    };
}// namespace Ailu::Editor
