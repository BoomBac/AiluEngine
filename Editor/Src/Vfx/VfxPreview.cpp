#include "Vfx/VfxPreview.h"
#include "Vfx/VfxCodec.h"

#include "Framework/Common/AssetSystem.h"
#include "Framework/Math/TransformMath.h"
#include "Framework/Math/Transform.h"
#include "Render/Camera.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Render/Vfx/VfxRenderData.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <cmath>

namespace Ailu::Editor
{
    namespace
    {
        bool IsFiniteSettings(const VfxPreviewSettings &settings)
        {
            return std::isfinite(settings._fixed_step) && settings._fixed_step >= 1.0f / 240.0f && settings._fixed_step <= 1.0f / 15.0f &&
                   settings._width > 0u && settings._height > 0u && settings._width <= 512u && settings._height <= 512u &&
                   settings._step_budget_per_update > 0u && settings._step_budget_per_update <= 120u && std::isfinite(settings._max_seek_time) &&
                   settings._max_seek_time > 0.0f && settings._max_seek_time <= 30.0f && std::isfinite(settings._playback_speed) &&
                   settings._playback_speed >= 0.0f && settings._playback_speed <= 64.0f && std::isfinite(settings._camera_fov) &&
                   settings._camera_fov >= 10.0f && settings._camera_fov <= 120.0f && std::isfinite(settings._camera_position.x) &&
                   std::isfinite(settings._camera_position.y) && std::isfinite(settings._camera_position.z) && std::isfinite(settings._camera_target.x) &&
                   std::isfinite(settings._camera_target.y) && std::isfinite(settings._camera_target.z) && std::isfinite(settings._emitter_position.x) &&
                   std::isfinite(settings._emitter_position.y) && std::isfinite(settings._emitter_position.z) &&
                   std::abs(settings._emitter_position.x) <= 100000.0f && std::abs(settings._emitter_position.y) <= 100000.0f &&
                   std::abs(settings._emitter_position.z) <= 100000.0f && std::isfinite(settings._emitter_velocity.x) &&
                   std::isfinite(settings._emitter_velocity.y) && std::isfinite(settings._emitter_velocity.z) &&
                   std::abs(settings._emitter_velocity.x) <= 1000.0f && std::abs(settings._emitter_velocity.y) <= 1000.0f &&
                   std::abs(settings._emitter_velocity.z) <= 1000.0f && std::isfinite(settings._emitter_rotation_radians.x) &&
                   std::isfinite(settings._emitter_rotation_radians.y) && std::isfinite(settings._emitter_rotation_radians.z) &&
                   std::abs(settings._emitter_rotation_radians.x) <= 62.831853f && std::abs(settings._emitter_rotation_radians.y) <= 62.831853f &&
                   std::abs(settings._emitter_rotation_radians.z) <= 62.831853f && std::isfinite(settings._exposure_ev) && settings._exposure_ev >= -16.0f &&
                   settings._exposure_ev <= 16.0f;
        }

        Transform PreviewEmitterTransform(const VfxPreviewSettings &settings)
        {
            // Stored settings are radians; the engine's Vector3 Euler constructor accepts degrees.
            constexpr f32 kRadiansToDegrees = 57.295779513082320876f;
            return Transform(settings._emitter_position, Quaternion::EulerAngles(settings._emitter_rotation_radians * kRadiansToDegrees),
                             Vector3f(1.0f));
        }

        Matrix4x4f PreviewEmitterMatrix(const VfxPreviewSettings &settings)
        {
            const auto transform = PreviewEmitterTransform(settings);
            Matrix4x4f matrix = transform._rotation.ToMat4f();
            matrix[3][0] = transform._position.x;
            matrix[3][1] = transform._position.y;
            matrix[3][2] = transform._position.z;
            return matrix;
        }

        f32 EstimateEffectRadius(const VfxEffectDesc &description, const VfxPreviewSettings &settings)
        {
            // A local estimate copy includes current defaults/desired overrides without changing the shared asset.
            VfxEffectDesc effective = description;
            for (const auto &parameter: description._parameters)
            {
                VfxParameterValue value = parameter._default_value;
                const auto override_value = std::find_if(settings._parameter_overrides.begin(), settings._parameter_overrides.end(),
                        [&](const auto &entry) { return entry._parameter_id == parameter._id; });
                if (override_value != settings._parameter_overrides.end())
                    DecodeVfxParameterValue(override_value->_value_json, parameter, value);
                for (const auto &binding: parameter._bindings)
                {
                    auto emitter = std::find_if(effective._emitters.begin(), effective._emitters.end(),
                            [&](const auto &entry) { return entry._id == binding._emitter_id; });
                    if (emitter == effective._emitters.end())
                        continue;
                    if (binding._target == EVfxParameterTarget::kSizeMultiplier)
                    {
                        emitter->_initialize._size_x._min *= value._value.x;
                        emitter->_initialize._size_x._max *= value._value.x;
                        emitter->_initialize._size_y._min *= value._value.x;
                        emitter->_initialize._size_y._max *= value._value.x;
                        for (auto &renderer: emitter->_renderers)
                            renderer._trail._width *= value._value.x;
                    }
                    else if (binding._target == EVfxParameterTarget::kBirthVelocity)
                    {
                        const f32 speed = std::max(std::abs(emitter->_initialize._speed._min), std::abs(emitter->_initialize._speed._max)) +
                                          Math::Magnitude(Vector3f(value._value.x, value._value.y, value._value.z));
                        emitter->_initialize._speed = {speed, speed};
                    }
                    else if (binding._target == EVfxParameterTarget::kAcceleration)
                        emitter->_update._acceleration += Vector3f(value._value.x, value._value.y, value._value.z);
                }
            }
            f32 radius = 0.5f;
            f32 motion_duration = 0.0f;
            for (const auto &emitter: effective._emitters)
            {
                const f32 life = std::min(std::max(emitter._initialize._lifetime._min, emitter._initialize._lifetime._max), 30.0f);
                if (emitter._enabled)
                {
                    const bool has_particle_output = std::any_of(emitter._renderers.begin(), emitter._renderers.end(),
                            [](const auto &renderer) { return renderer._type != EVfxRendererType::kTrail; });
                    const bool has_particle_emission = emitter._emission._rate > 0.0f ||
                            std::any_of(emitter._emission._bursts.begin(), emitter._emission._bursts.end(),
                                        [](const auto &burst) { return burst._count != 0u; });
                    const f32 drain_motion = emitter._space == EVfxSimulationSpace::kLocal && has_particle_output && has_particle_emission ? life : 0.0f;
                    motion_duration = std::max(motion_duration, emitter._loop ? settings._max_seek_time :
                                               std::min(settings._max_seek_time, emitter._start_delay + emitter._duration + drain_motion));
                }
                const f32 speed = std::max(std::abs(emitter._initialize._speed._min), std::abs(emitter._initialize._speed._max));
                const f32 shape_radius = std::max(emitter._initialize._shape._radius, Math::Magnitude(emitter._initialize._shape._size) * 0.5f);
                const f32 accel = Math::Magnitude(emitter._update._gravity) + Math::Magnitude(emitter._update._acceleration);
                f32 curve_scale = 1.0f;
                for (const auto &key: emitter._update._size_over_lifetime._keys)
                {
                    curve_scale = std::max(curve_scale, std::abs(key._value));
                }
                const f32 size_x = std::max(std::abs(emitter._initialize._size_x._min), std::abs(emitter._initialize._size_x._max)) * curve_scale;
                const f32 size_y = std::max(std::abs(emitter._initialize._size_y._min), std::abs(emitter._initialize._size_y._max)) * curve_scale;
                f32 size = size_x + size_y;
                f32 stretch_extension = 0.0f;
                for (const auto &renderer: emitter._renderers)
                {
                    if (renderer._type == EVfxRendererType::kTrail)
                    {
                        f32 width_scale = 1.0f;
                        for (const auto &key: renderer._trail._width_over_length._keys)
                            width_scale = std::max(width_scale, key._value);
                        size = std::max(size, renderer._trail._width * width_scale * 0.5f);
                    }
                    if (renderer._type == EVfxRendererType::kMesh)
                    {
                        // Create resolves Mesh resources in the frontend upload phase. Camera changes only borrow the current snapshot.
                        const auto mesh = AssetSystem::Get().GetHandle<Render::Mesh>(renderer._mesh_guid).Resolve();
                        if (mesh != nullptr && renderer._mesh_submesh < mesh->SubmeshCount() &&
                            renderer._mesh_submesh + 1u < mesh->BoundBox().size())
                        {
                            const auto &bounds = mesh->GetBoundBox(static_cast<u16>(renderer._mesh_submesh + 1u));
                            const f64 x = std::max(std::abs(bounds._min.x), std::abs(bounds._max.x)) *
                                          static_cast<f64>(renderer._mesh_scale.x) * size_x;
                            const f64 y = std::max(std::abs(bounds._min.y), std::abs(bounds._max.y)) *
                                          static_cast<f64>(renderer._mesh_scale.y) * size_y;
                            const f64 z = std::max(std::abs(bounds._min.z), std::abs(bounds._max.z)) *
                                          static_cast<f64>(renderer._mesh_scale.z) * size_x;
                            size = std::max(size, static_cast<f32>(std::hypot(x, y, z)));
                        }
                    }
                    if (renderer._type == EVfxRendererType::kStretchedBillboard)
                        stretch_extension =
                                std::max(stretch_extension, std::min(Render::kVfxMaxStretchExtension, (speed + accel * life) * Render::kVfxStretchSeconds));
                }
                radius = std::max(radius, shape_radius + speed * life + 0.5f * accel * life * life + size + stretch_extension);
            }
            return radius + Math::Magnitude(settings._emitter_velocity) * motion_duration;
        }
    }// namespace

    Ref<VfxPreview> VfxPreview::Create(const Guid &asset_guid, u64 asset_revision, Ref<const VfxAsset> asset, u64 snapshot_revision,
                                       const VfxPreviewSettings &settings, String &error)
    {
        if (Render::RenderPipeline::Instance() == nullptr)
        {
            error = "preview_graphics_unavailable";
            return nullptr;
        }
        if (asset == nullptr || asset_guid.IsEmpty())
        {
            error = "asset_not_found";
            return nullptr;
        }
        if (!IsFiniteSettings(settings))
        {
            error = "invalid_preview_settings";
            return nullptr;
        }

        Ref<VfxPreview> preview(new VfxPreview());
        preview->_asset = std::move(asset);
        preview->_settings = settings;
        if (!preview->_settings._use_seed_override)
        {
            preview->_settings._seed = preview->_asset->GetDescription()._seed;
        }
        preview->_status._asset_guid = asset_guid;
        preview->_status._asset_revision = asset_revision;
        preview->_status._snapshot_revision = snapshot_revision;

        preview->_scene = MakeRef<SceneManagement::Scene>("VfxPreview", true);
        preview->_scene->GetRegister().GetSystem<ECS::VfxSystem>()->SetRuntimeScene(true);
        preview->_scene->GetRegister().GetSystem<ECS::VfxSystem>()->SetAutoDestroyAllowed(false);
        if (settings._ground)
        {
            auto ground_mesh = AssetSystem::Get().LoadSnapshot<Render::Mesh>("Meshs/src_res/plane.alasset");
            auto ground_material = AssetSystem::Get().LoadSnapshot<Render::Material>("Materials/StandardPBR.alasset");
            if (ground_mesh == nullptr || ground_material == nullptr)
            {
                error = "preview_ground_resource_unavailable";
                return nullptr;
            }
            const ECS::Entity ground = preview->_scene->AddObject(ground_mesh, ground_material);
            if (auto *ground_transform = preview->_scene->GetRegister().GetComponent<ECS::TransformComponent>(ground))
            {
                ground_transform->SetLocalPosition(Vector3f(settings._emitter_position.x, -0.05f, settings._emitter_position.z));
                ground_transform->SetLocalScale(Vector3f(20.0f, 1.0f, 20.0f));
            }
        }
        preview->_effect_entity = preview->_scene->AddObject("VfxPreviewEffect");
        auto *transform = preview->_scene->GetRegister().GetComponent<ECS::TransformComponent>(preview->_effect_entity);
        auto &component = preview->_scene->GetRegister().AddComponent<ECS::VfxComponent>(preview->_effect_entity);
        component._asset_guid = asset_guid;
        component._play_on_awake = false;
        component._auto_destroy = false;
        component._has_seed_override = settings._use_seed_override;
        component._seed_override = settings._seed;
        if (transform != nullptr)
        {
            transform->SetLocalPosition(settings._emitter_position);
            transform->SetLocalRotation(PreviewEmitterTransform(settings)._rotation);
        }
        preview->_scene->GetRegister().ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
        auto *system = preview->_scene->GetRegister().GetSystem<ECS::VfxSystem>();
        VfxSimulationConfig config;
        config._fixed_step = settings._fixed_step;
        config._max_steps_per_advance = 1u;
        if (!system->BindPreview(preview->_scene->GetRegister(), preview->_effect_entity, preview->_asset, preview->_status._asset_revision, snapshot_revision,
                                 config, settings._use_seed_override, settings._seed, error))
            return nullptr;
        if (!system->CopyPinnedAssets(preview->_effect_entity, preview->_pinned_assets, error))
            return nullptr;
        // Create runs in frontend upload. Camera setters and business callbacks never load GPU resources.
        for (const auto &pinned: preview->_pinned_assets)
            for (const auto &emitter: pinned._asset_snapshot->GetDescription()._emitters)
                for (const auto &renderer: emitter._renderers)
                    if (renderer._type == EVfxRendererType::kMesh && !renderer._mesh_guid.IsEmpty())
                        (void) AssetSystem::Get().LoadSnapshot<Render::Mesh>(renderer._mesh_guid);
        preview->_trigger_plan.reserve(512u);
        if (!settings._isolate_emitter_ids.empty() &&
            !system->SetPreviewRendererFilter(preview->_effect_entity, settings._isolate_emitter_ids, error))
        {
            return nullptr;
        }
        // Validate every override before applying any, then queue them before the initial zero-time birth boundary.
        std::unordered_set<Guid, GuidHasher> parameter_ids;
        for (const auto &override_value: settings._parameter_overrides)
        {
            const auto &parameters = preview->_asset->GetDescription()._parameters;
            const auto found = std::find_if(parameters.begin(), parameters.end(),
                    [&](const auto &parameter) { return parameter._id == override_value._parameter_id; });
            VfxParameterValue parsed;
            if (found == parameters.end() || !parameter_ids.insert(override_value._parameter_id).second ||
                !DecodeVfxParameterValue(override_value._value_json, *found, parsed))
            {
                error = "invalid_preview_parameter_override";
                return nullptr;
            }
        }
        for (const auto &override_value: settings._parameter_overrides)
        {
            if (!preview->SetParameter(override_value._parameter_id, override_value._value_json, error))
                return nullptr;
        }
        if (!system->RestartPreview(preview->_scene->GetRegister(), preview->_effect_entity, error))
        {
            return nullptr;
        }

        preview->_render_target =
                Render::RenderTexture::Create(settings._width, settings._height, "VfxPreviewTarget", Render::ERenderTargetFormat::kDefault, false, true);
        if (preview->_render_target == nullptr)
        {
            error = "preview_target_create_failed";
            return nullptr;
        }
        preview->_camera = MakeScope<Render::Camera>();
        preview->_camera->Type(Render::ECameraType::kPerspective);
        preview->_camera->Near(0.05f);
        const f32 effect_radius = preview->EstimateCompositionRadius(settings);
        if (!std::isfinite(effect_radius) || effect_radius > 50000.0f)
        {
            error = "preview_effect_bounds_exceed_camera_limit";
            return nullptr;
        }
        preview->_camera->VerticalFov(settings._camera_fov);
        const Vector3f camera_target = settings._camera_target + settings._emitter_position;
        Vector3f camera_position = settings._camera_position + settings._emitter_position;
        if (settings._camera_auto_fit)
        {
            const f32 fov_radians = settings._camera_fov * 0.017453292519943295f;
            const f32 aspect = static_cast<f32>(settings._width) / settings._height;
            const f32 vertical_tangent = std::tan(fov_radians * 0.5f);
            const f32 limiting_tangent = std::min(vertical_tangent, vertical_tangent * aspect);
            const f32 distance = effect_radius / limiting_tangent * 1.2f;
            camera_position = camera_target - Vector3f::kForward * distance;
            preview->_camera->Far(distance + effect_radius * 1.5f + 10.0f);
            preview->_camera->Near(std::max(0.01f, distance - effect_radius * 1.5f));
        }
        else
            preview->_camera->Far(std::max(1000.0f, Math::Magnitude(camera_target - camera_position) + effect_radius * 1.5f));
        preview->_actual_camera_position = camera_position;
        preview->_actual_camera_target = camera_target;
        preview->_camera->Position(camera_position);
        preview->_camera->OutputSize(settings._width, settings._height);
        preview->_camera->LookTo(camera_target - camera_position, Vector3f::kUp);
        preview->_camera->TargetTexture(preview->_render_target.get());
        preview->_camera->_anti_aliasing = settings._anti_aliasing;
        preview->_camera->_is_scene_camera = false;
        preview->_camera->_is_render_sky_box = false;
        preview->_camera->ExposureMode(Render::EExposureMode::kLegacyManual);
        auto physical_settings = preview->_camera->PhysicalSettings();
        physical_settings._exposure_compensation_ev = settings._exposure_ev;
        preview->_camera->PhysicalSettings(physical_settings);
        {
            preview->_scene->PrepareForRender();
        }
        preview->_status._seek_state = EVfxPreviewSeekState::kCompleted;
        preview->_status._render_pending = true;
        preview->Inspect(error);
        return preview;
    }

    bool VfxPreview::ArePinnedAssetsCurrent() const
    {
        auto *resources = AssetSystem::TryGet();
        if (_closed || resources == nullptr || _pinned_assets.empty())
            return false;
        for (const auto &pinned: _pinned_assets)
        {
            const auto handle = resources->GetHandle<VfxAsset>(pinned._asset_guid);
            if (!handle.IsValid() || handle.GetRevision() != pinned._snapshot_revision)
                return false;
        }
        return true;
    }

    f32 VfxPreview::EstimateCompositionRadius(const VfxPreviewSettings &settings) const
    {
        VfxPreviewSettings child_settings = settings;
        child_settings._parameter_overrides.clear();
        child_settings._emitter_velocity = Vector3f::kZero;
        Vector<f32> radii(_pinned_assets.size(), -1.0f);
        Vector<u8> visiting(_pinned_assets.size(), 0u);
        // Memoize the DAG: a shared descendant must not multiply camera work across every ancestor path.
        const auto branch_radius = [&](const auto &self, size_t index) -> f32
        {
            if (radii[index] >= 0.0f)
                return radii[index];
            if (visiting[index] != 0u || !_pinned_assets[index]._asset_snapshot)
                return 100000.0f;
            visiting[index] = 1u;
            const auto &description = _pinned_assets[index]._asset_snapshot->GetDescription();
            f32 child_radius = 0.0f;
            for (const auto &event: description._events)
            {
                const auto child = std::find_if(_pinned_assets.begin(), _pinned_assets.end(),
                        [&](const auto &pinned) { return pinned._asset_guid == event._child_asset_guid; });
                if (child != _pinned_assets.end())
                    child_radius = std::max(child_radius, self(self, static_cast<size_t>(child - _pinned_assets.begin())));
            }
            visiting[index] = 0u;
            radii[index] = EstimateEffectRadius(description, child_settings) + child_radius;
            return radii[index];
        };
        f32 child_radius = 0.0f;
        for (const auto &event: _asset->GetDescription()._events)
        {
            const auto child = std::find_if(_pinned_assets.begin(), _pinned_assets.end(),
                    [&](const auto &pinned) { return pinned._asset_guid == event._child_asset_guid; });
            if (child != _pinned_assets.end())
                child_radius = std::max(child_radius, branch_radius(branch_radius, static_cast<size_t>(child - _pinned_assets.begin())));
        }
        return EstimateEffectRadius(_asset->GetDescription(), settings) + child_radius;
    }

    bool VfxPreview::Trigger(Guid event_id, String &error)
    {
        if (_closed || _scene == nullptr)
        {
            error = "preview_closed";
            return false;
        }
        if (_trigger_plan.size() >= 512u)
        {
            error = "preview_trigger_plan_budget_exceeded";
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        if (!Inspect(error) || system == nullptr)
            return false;
        const auto &events = _asset->GetDescription()._events;
        const auto binding = std::find_if(events.begin(), events.end(), [&](const auto &event) { return event._id == event_id; });
        if (binding == events.end() || binding->_trigger != EVfxEventTrigger::kGameplay || !_status._runtime._dispatch_enabled)
            return system->Trigger(_scene->GetRegister(), _effect_entity, event_id, error);
        // Preserve insertion order if a new request joins an older replay request at this same next-tick boundary.
        for (auto &trigger: _trigger_plan)
        {
            if (!trigger._delivered && trigger._tick <= _status._tick + 1u)
            {
                if (!system->Trigger(_scene->GetRegister(), _effect_entity, trigger._event_id, error))
                    return false;
                trigger._delivered = true;
            }
        }
        if (!system->Trigger(_scene->GetRegister(), _effect_entity, event_id, error))
            return false;
        // System Trigger only queues for the next fixed tick, even while paused. Replay records the same ordered request.
        _trigger_plan.push_back({event_id, _status._tick + 1u, true});
        return Inspect(error);
    }

    bool VfxPreview::AdvanceSteps(u32 steps, String &error)
    {
        auto *system = _scene ? _scene->GetRegister().GetSystem<ECS::VfxSystem>() : nullptr;
        if (system == nullptr || steps > _settings._step_budget_per_update || !Inspect(error))
        {
            if (error.empty())
                error = "preview_step_budget_exceeded";
            return false;
        }
        while (steps > 0u)
        {
            const u64 before_tick = _status._tick;
            for (auto &trigger: _trigger_plan)
            {
                if (!trigger._delivered && trigger._tick <= before_tick + 1u)
                {
                    if (!system->Trigger(_scene->GetRegister(), _effect_entity, trigger._event_id, error))
                        return false;
                    trigger._delivered = true;
                }
            }
            u32 batch = steps;
            for (const auto &trigger: _trigger_plan)
            {
                if (!trigger._delivered && trigger._tick > before_tick + 1u)
                    batch = static_cast<u32>(std::min<u64>(batch, trigger._tick - before_tick - 1u));
            }
            if (!system->StepPreview(_effect_entity, batch, _settings._step_budget_per_update, error,
                                     PreviewEmitterMatrix(_settings), _settings._emitter_velocity) || !Inspect(error))
                return false;
            steps -= batch;
            if (_status._tick == before_tick || _status._playback_state == EVfxInstanceState::kFinished)
                break;
        }
        return true;
    }

    bool VfxPreview::Stop(bool clear, String &error)
    {
        if (_closed || _scene == nullptr)
        {
            error = "preview_closed";
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        const auto action = clear ? ECS::EVfxPlaybackAction::kStopAndClear : ECS::EVfxPlaybackAction::kStopEmitting;
        if (system == nullptr || !system->Control(_scene->GetRegister(), _effect_entity, action, error))
            return false;
        _trigger_plan.clear();
        _playback_accumulator = 0.0;
        _status._seek_state = EVfxPreviewSeekState::kIdle;
        ++_generation;
        _generation_token->store(_generation, std::memory_order_release);
        _scene->PrepareForRender();
        _render_ready_token->store(0u, std::memory_order_release);
        _status._render_pending = true;
        return Inspect(error);
    }

    bool VfxPreview::SetParameter(Guid parameter_id, StringView value_json, String &error)
    {
        if (_closed || !_scene)
        {
            error = "preview_closed";
            return false;
        }
        const auto &parameters = _asset->GetDescription()._parameters;
        const auto found = std::find_if(parameters.begin(), parameters.end(), [&](const auto &parameter) { return parameter._id == parameter_id; });
        if (found == parameters.end())
        {
            error = "parameter_not_found";
            return false;
        }
        VfxParameterValue parsed;
        VfxCodecResult validation;
        if (!DecodeVfxParameterValue(value_json, *found, parsed, &validation))
        {
            error = validation._error_code + ": " + validation._message;
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        if (!system || !system->SetParameter(_scene->GetRegister(), _effect_entity, parameter_id, parsed, error))
            return false;
        const String normalized = EncodeVfxParameterValue(parsed);
        auto override_value = std::find_if(_settings._parameter_overrides.begin(), _settings._parameter_overrides.end(),
                [&](const auto &value) { return value._parameter_id == parameter_id; });
        if (override_value == _settings._parameter_overrides.end())
            _settings._parameter_overrides.push_back({parameter_id, normalized});
        else
            override_value->_value_json = normalized;
        _parameter_camera_dirty = true;
        return Inspect(error);
    }

    bool VfxPreview::ClearParameter(Guid parameter_id, String &error)
    {
        if (_closed || !_scene)
        {
            error = "preview_closed";
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        if (!system || !system->ClearParameter(_scene->GetRegister(), _effect_entity, parameter_id, error))
            return false;
        std::erase_if(_settings._parameter_overrides, [&](const auto &value) { return value._parameter_id == parameter_id; });
        _parameter_camera_dirty = true;
        return Inspect(error);
    }

    bool VfxPreview::Inspect(String &error)
    {
        if (_scene == nullptr || _effect_entity == ECS::kInvalidEntity)
        {
            error = "preview_closed";
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        if (system == nullptr || !system->Inspect(_scene->GetRegister(), _effect_entity, _status._runtime, error))
        {
            return false;
        }
        _status._tick = _status._runtime._diagnostics._tick;
        _status._actual_time = _status._runtime._simulation_time;
        _status._playback_state = _status._runtime._state;
        _status._asset_revision = _status._runtime._asset_revision;
        _status._snapshot_revision = _status._runtime._snapshot_revision;
        return true;
    }

    bool VfxPreview::Update(f32 frame_delta, String &error)
    {
        if (_closed || _scene == nullptr || !std::isfinite(frame_delta) || frame_delta < 0.0f)
        {
            error = "invalid_preview_update";
            return false;
        }
        if (_status._seek_state == EVfxPreviewSeekState::kRunning)
        {
            const u64 target_tick = static_cast<u64>(std::floor(_status._requested_time / _settings._fixed_step + 1e-6));
            const u64 remaining = target_tick > _status._tick ? target_tick - _status._tick : 0u;
            const u32 steps = static_cast<u32>(std::min<u64>(remaining, _settings._step_budget_per_update));
            if (steps != 0u)
            {
                if (!AdvanceSteps(steps, error))
                {
                    _status._seek_state = EVfxPreviewSeekState::kFailed;
                    _status._error = error;
                    return false;
                }
                _scene->PrepareForRender();
                _render_ready_token->store(0u, std::memory_order_release);
                _status._render_pending = true;
            }
            if (remaining <= steps)
            {
                _status._seek_state = EVfxPreviewSeekState::kCompleted;
            }
        }
        else if ((_status._playback_state == EVfxInstanceState::kPlaying || _status._playback_state == EVfxInstanceState::kDraining) && frame_delta > 0.0f)
        {
            const f32 scaled_delta = frame_delta * _settings._playback_speed;
            _playback_accumulator = std::min(_playback_accumulator + std::min(scaled_delta, 0.25f), 0.25);
            const u32 steps =
                    static_cast<u32>(std::min<f64>(std::floor(_playback_accumulator / _settings._fixed_step + 1e-6), _settings._step_budget_per_update));
            if (steps != 0u)
            {
                if (!AdvanceSteps(steps, error))
                    return false;
                _scene->PrepareForRender();
                _playback_accumulator -= static_cast<f64>(steps) * _settings._fixed_step;
                _render_ready_token->store(0u, std::memory_order_release);
                _status._render_pending = true;
            }
        }
        if (!Inspect(error))
        {
            return false;
        }
        // Pause preserves both runtime output and its fitted camera until queued values actually commit.
        if (_parameter_camera_dirty && std::none_of(_status._runtime._parameters.begin(), _status._runtime._parameters.end(),
                [](const auto &parameter) { return parameter._has_pending; }))
        {
            if (!ConfigureCamera(_settings, error, false))
                return false;
            _parameter_camera_dirty = false;
        }
        if (_status._seek_state == EVfxPreviewSeekState::kRunning &&
            (_status._tick >= static_cast<u64>(std::floor(_status._requested_time / _settings._fixed_step + 1e-6)) ||
             _status._playback_state == EVfxInstanceState::kFinished))
            _status._seek_state = EVfxPreviewSeekState::kCompleted;
        return true;
    }

    bool VfxPreview::Seek(f64 requested_time, String &error)
    {
        if (_asset && std::any_of(_asset->GetDescription()._emitters.begin(), _asset->GetDescription()._emitters.end(),
            [](const auto &emitter) { return emitter._backend == EVfxBackend::kGpu; }))
        {
            error = "gpu_preview_seek_unsupported";
            return false;
        }
        if (_closed || !std::isfinite(requested_time) || requested_time < 0.0 || requested_time > _settings._max_seek_time)
        {
            error = "invalid_seek_time";
            return false;
        }

        const u64 target_tick = static_cast<u64>(std::floor(requested_time / _settings._fixed_step + 1e-6));
        if (target_tick < _status._tick)
        {
            auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
            if (system == nullptr || !system->RestartPreview(_scene->GetRegister(), _effect_entity, error))
            {
                return false;
            }
            for (auto &trigger: _trigger_plan)
                trigger._delivered = false;
            _scene->PrepareForRender();
            if (!Inspect(error))
            {
                return false;
            }
        }

        _playback_accumulator = 0.0;
        _status._requested_time = requested_time;
        _status._render_pending = true;
        _status._seek_state = target_tick == _status._tick ? EVfxPreviewSeekState::kCompleted : EVfxPreviewSeekState::kRunning;
        _status._error.clear();
        ++_generation;
        _generation_token->store(_generation, std::memory_order_release);
        _camera->MarkTemporalHistoryReset();
        return true;
    }

    bool VfxPreview::Play(String &error)
    {
        if (_closed)
        {
            error = "preview_closed";
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        if (system == nullptr || !system->Control(_scene->GetRegister(), _effect_entity, ECS::EVfxPlaybackAction::kPlay, error))
        {
            return false;
        }
        _status._seek_state = EVfxPreviewSeekState::kIdle;
        _scene->PrepareForRender();
        _render_ready_token->store(0u, std::memory_order_release);
        _status._render_pending = true;
        return Inspect(error);
    }

    bool VfxPreview::Pause(String &error)
    {
        if (_closed)
        {
            error = "preview_closed";
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        if (_status._playback_state == EVfxInstanceState::kPaused)
        {
            return true;
        }
        if (system == nullptr || !system->Control(_scene->GetRegister(), _effect_entity, ECS::EVfxPlaybackAction::kPause, error))
        {
            return false;
        }
        return Inspect(error);
    }

    bool VfxPreview::Restart(String &error)
    {
        if (_closed)
        {
            error = "preview_closed";
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        if (system == nullptr || !system->RestartPreview(_scene->GetRegister(), _effect_entity, error))
        {
            return false;
        }
        _trigger_plan.clear();
        _playback_accumulator = 0.0;
        _status._requested_time = 0.0;
        _status._seek_state = EVfxPreviewSeekState::kCompleted;
        ++_generation;
        _generation_token->store(_generation, std::memory_order_release);
        _scene->PrepareForRender();
        _camera->MarkTemporalHistoryReset();
        _render_ready_token->store(0u, std::memory_order_release);
        _status._render_pending = true;
        return Inspect(error);
    }

    bool VfxPreview::Step(String &error)
    {
        if (_closed)
        {
            error = "preview_closed";
            return false;
        }
        if (!AdvanceSteps(1u, error))
            return false;
        // Manual Step freezes subsequent frame updates, regardless of whether playback was running before this one tick.
        if ((_status._playback_state == EVfxInstanceState::kPlaying || _status._playback_state == EVfxInstanceState::kDraining) && !Pause(error))
            return false;
        _scene->PrepareForRender();
        _render_ready_token->store(0u, std::memory_order_release);
        _status._render_pending = true;
        _status._seek_state = EVfxPreviewSeekState::kCompleted;
        return Inspect(error);
    }

    bool VfxPreview::SetCamera(const VfxPreviewSettings &settings, String &error)
    {
        return ConfigureCamera(settings, error, true);
    }

    bool VfxPreview::ConfigureCamera(const VfxPreviewSettings &settings, String &error, bool invalidate_capture)
    {
        if (_closed || !IsFiniteSettings(settings))
        {
            error = "invalid_preview_settings";
            return false;
        }
        _settings._camera_position = settings._camera_position;
        _settings._camera_target = settings._camera_target;
        _settings._camera_fov = settings._camera_fov;
        _settings._camera_auto_fit = settings._camera_auto_fit;
        _settings._exposure_ev = settings._exposure_ev;
        _settings._anti_aliasing = settings._anti_aliasing;
        _settings._background = settings._background;
        _settings._background_name = settings._background_name;
        _settings._emitter_position = settings._emitter_position;
        _settings._emitter_rotation_radians = settings._emitter_rotation_radians;
        _settings._width = settings._width;
        _settings._height = settings._height;
        Vector3f camera_target = _settings._camera_target + _settings._emitter_position;
        Vector3f camera_position = _settings._camera_position + _settings._emitter_position;
        if (_settings._camera_auto_fit)
        {
            const f32 radius = EstimateCompositionRadius(_settings);
            if (!std::isfinite(radius) || radius > 50000.0f)
            {
                error = "preview_effect_bounds_exceed_camera_limit";
                return false;
            }
            const f32 fov_radians = _settings._camera_fov * 0.017453292519943295f;
            const f32 aspect = static_cast<f32>(_settings._width) / _settings._height;
            const f32 vertical_tangent = std::tan(fov_radians * 0.5f);
            const f32 limiting_tangent = std::min(vertical_tangent, vertical_tangent * aspect);
            const f32 distance = radius / limiting_tangent * 1.2f;
            if (!std::isfinite(distance) || distance > 100000.0f)
            {
                error = "preview_camera_distance_exceeded";
                return false;
            }
            camera_position = camera_target - Vector3f::kForward * distance;
            _camera->Near(std::max(0.01f, distance - radius * 1.5f));
            _camera->Far(distance + radius * 1.5f + 10.0f);
        }
        else
        {
            const f32 radius = EstimateCompositionRadius(_settings);
            _camera->Far(std::max(1000.0f, Math::Magnitude(camera_target - camera_position) + radius * 1.5f));
        }
        _actual_camera_position = camera_position;
        _actual_camera_target = camera_target;
        _camera->Position(camera_position);
        _camera->VerticalFov(_settings._camera_fov);
        _camera->OutputSize(_settings._width, _settings._height);
        _camera->LookTo(camera_target - camera_position, Vector3f::kUp);
        _camera->_anti_aliasing = _settings._anti_aliasing;
        _camera->_is_render_sky_box = false;
        auto physical_settings = _camera->PhysicalSettings();
        physical_settings._exposure_compensation_ev = _settings._exposure_ev;
        _camera->PhysicalSettings(physical_settings);
        if (_settings._width != _render_target->Width() || _settings._height != _render_target->Height())
        {
            _render_target =
                    Render::RenderTexture::Create(_settings._width, _settings._height, "VfxPreviewTarget", Render::ERenderTargetFormat::kDefault, false, true);
            if (_render_target == nullptr)
            {
                error = "preview_target_resize_failed";
                return false;
            }
            _camera->TargetTexture(_render_target.get());
        }
        _camera->MarkDirty();
        _camera->MarkTemporalHistoryReset();
        // A parameter commit belongs to the current seek/capture generation, like normal fixed-step advancement.
        if (invalidate_capture)
        {
            ++_generation;
            _generation_token->store(_generation, std::memory_order_release);
        }
        _render_ready_token->store(0u, std::memory_order_release);
        _status._render_pending = true;
        return true;
    }

    bool VfxPreview::SetFilter(Vector<Guid> emitter_ids, String &error)
    {
        if (_closed || emitter_ids.size() > 256u)
        {
            error = "invalid_emitter_filter";
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        if (system == nullptr || !system->SetPreviewRendererFilter(_effect_entity, emitter_ids, error))
        {
            return false;
        }
        _settings._isolate_emitter_ids = std::move(emitter_ids);
        _camera->MarkTemporalHistoryReset();
        ++_generation;
        _generation_token->store(_generation, std::memory_order_release);
        _status._render_pending = true;
        return true;
    }

    void VfxPreview::CancelSeek()
    {
        if (_status._seek_state == EVfxPreviewSeekState::kRunning)
        {
            _status._seek_state = EVfxPreviewSeekState::kCancelled;
        }
    }

    u64 VfxPreview::SubmitRender(Render::RenderPipeline &pipeline, Render::CaptureGraphCompletion completion)
    {
        if (_closed || _scene == nullptr || _camera == nullptr || _status._seek_state == EVfxPreviewSeekState::kRunning ||
            _status._seek_state == EVfxPreviewSeekState::kFailed)
            return 0u;
        const u64 generation = _generation;
        const auto generation_token = std::weak_ptr<std::atomic<u64>>(_generation_token);
        const auto is_current = [generation_token, generation]()
        {
            const auto token = generation_token.lock();
            return token != nullptr && token->load(std::memory_order_acquire) == generation;
        };
        const auto ready_token = std::weak_ptr<std::atomic<u64>>(_render_ready_token);
        const auto on_recorded = [generation_token, ready_token, generation](bool recorded)
        {
            const auto token = generation_token.lock();
            const auto ready = ready_token.lock();
            if (token != nullptr && ready != nullptr && recorded && token->load(std::memory_order_acquire) == generation)
            {
                ready->store(generation, std::memory_order_release);
            }
        };
        Render::RenderRequest request = Render::MakeCameraRenderRequest();
        request._enable_shadows = false;
        request._force_deferred_lit = true;
        request._override_background = true;
        request._background_color = _settings._background;
        request._override_exposure = true;
        request._exposure_ev = _settings._exposure_ev;
        const auto scene = std::static_pointer_cast<const SceneManagement::Scene>(_scene);
        const u64 job = pipeline.SubmitCapture(scene, *_camera, request, std::move(completion), is_current, on_recorded);
        if (job != 0u)
        {
            ++_status._render_generation;
            _status._render_pending = true;
        }
        return job;
    }

    VfxPreviewStatus VfxPreview::GetStatus() const
    {
        auto status = _status;
        status._trigger_plan_count = static_cast<u32>(_trigger_plan.size());
        for (const auto &trigger: _trigger_plan)
        {
            if (trigger._delivered)
                continue;
            ++status._trigger_plan_pending;
            if (status._next_trigger_tick == 0u || trigger._tick < status._next_trigger_tick)
                status._next_trigger_tick = trigger._tick;
        }
        status._generation = _generation;
        status._playback_speed = _settings._playback_speed;
        status._render_pending = _render_ready_token->load(std::memory_order_acquire) != _generation;
        return status;
    }

    bool VfxPreview::CopySamples(const Guid &emitter_id, u32 max_samples, Vector<VfxParticleSample> &out_samples, String &error, u64 instance_serial) const
    {
        if (_closed || max_samples == 0u || max_samples > 256u)
        {
            error = "sample_limit_out_of_range";
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        return system != nullptr && system->Sample(_scene->GetRegister(), _effect_entity, emitter_id, max_samples, out_samples, error, true, instance_serial);
    }

    bool VfxPreview::Observe(VfxParticleObservation &out_observation, String &error, u64 instance_serial) const
    {
        if (_closed || _scene == nullptr)
        {
            error = "preview_closed";
            return false;
        }
        auto *system = _scene->GetRegister().GetSystem<ECS::VfxSystem>();
        return system != nullptr && system->Observe(_scene->GetRegister(), _effect_entity, Guid::EmptyGuid(), out_observation, error, true, instance_serial);
    }

    void VfxPreview::Close()
    {
        if (_closed)
        {
            return;
        }
        _closed = true;
        ++_generation;
        _generation_token->store(_generation, std::memory_order_release);
        _status._seek_state = EVfxPreviewSeekState::kCancelled;
        _camera.reset();
        _render_target.reset();
        _scene.reset();
        _asset.reset();
        _pinned_assets.clear();
        _trigger_plan.clear();
    }
}// namespace Ailu::Editor
