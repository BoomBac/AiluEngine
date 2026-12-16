#include "Scene/EntitySerializer.h"
#include "Objects/Type.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Framework/Common/ThreadPool.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Vfx/VfxRenderData.h"
#include "Render/Camera.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/Scene.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxSystem.h"

#include <Ext/rapidjson/inc/document.h>
#include <filesystem>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>

using namespace Ailu;
namespace fs = std::filesystem;

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void RequireRevision(const char *stage, const char *name, u64 expected, u64 actual)
    {
        if (expected == actual) return;
        std::ostringstream message;
        message << stage << " changed " << name << ": expected " << expected << ", actual " << actual;
        throw std::runtime_error(message.str());
    }

    bool IsUnderArtifactRoot(const fs::path &path, const fs::path &artifact_root)
    {
        const fs::path relative = path.lexically_relative(artifact_root);
        if (relative.empty() || relative == "." || relative.is_absolute()) return false;
        auto part = relative.begin();
        if (part == relative.end() || *part == "..") return false;
        const String milestone = part->string();
        if (!milestone.starts_with("M2-") && !milestone.starts_with("M5-") && milestone != "M3-20261204" &&
            milestone != "AssetSystemStreaming_M5_20261205_01" &&
            milestone != "AssetSystemStreaming_MainMerge_20261206_01")
        {
            return false;
        }
        ++part;
        return part != relative.end() && *part != "..";
    }

    String ReadFile(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input) throw std::runtime_error("Could not open scene asset document");
        return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    Ref<const VfxEffectDesc> MakeDescription(bool looping, f32 rate, f32 lifetime, u32 capacity, bool initial_burst)
    {
        auto description = MakeRef<VfxEffectDesc>();
        description->_seed = 41u;
        description->_emitters.clear();
        VfxEmitterDesc emitter;
        emitter._name = looping ? "SceneFountain" : "AutoDestroyBurst";
        emitter._capacity = capacity;
        emitter._duration = looping ? 5.0f : 0.05f;
        emitter._loop = looping;
        emitter._initialize._lifetime = {lifetime, lifetime};
        emitter._initialize._speed = {0.25f, 0.25f};
        emitter._emission._rate = rate;
        if (initial_burst) emitter._emission._bursts.push_back({0.0f, 2u});
        description->_emitters.push_back(std::move(emitter));
        VfxCodecResult validation;
        Require(ValidateVfxEffect(*description, &validation), "VFX scene fixture must satisfy the production codec");
        return description;
    }

    u32 ParticleCount(const Render::VfxCpuRenderSnapshot &snapshot, ECS::Entity entity)
    {
        u32 count = 0u;
        for (const Render::VfxCpuEmitterPacket &packet: snapshot._emitters)
            if (packet._entity_identity == entity) count += static_cast<u32>(packet._particles.size());
        return count;
    }

    bool HasParticleEntity(const ECS::VfxRenderSnapshotList &snapshots, ECS::Entity entity)
    {
        for (const Ref<const Render::VfxCpuRenderSnapshot> &snapshot: snapshots)
            if (snapshot != nullptr)
                for (const Render::VfxCpuEmitterPacket &packet: snapshot->_emitters)
                    if (packet._entity_identity == entity) return true;
        return false;
    }

    u32 ParticleCount(const ECS::VfxRenderSnapshotList &snapshots, ECS::Entity entity)
    {
        u32 count = 0u;
        for (const Ref<const Render::VfxCpuRenderSnapshot> &snapshot: snapshots)
            if (snapshot != nullptr) count += ParticleCount(*snapshot, entity);
        return count;
    }

    u64 PacketTick(const ECS::VfxRenderSnapshotList &snapshots, ECS::Entity entity)
    {
        for (const Ref<const Render::VfxCpuRenderSnapshot> &snapshot: snapshots)
            if (snapshot != nullptr)
                for (const Render::VfxCpuEmitterPacket &packet: snapshot->_emitters)
                    if (packet._entity_identity == entity) return packet._tick;
        return 0u;
    }

    bool HasDependency(const Vector<AssetDependency> &dependencies, const Guid &guid)
    {
        for (const AssetDependency &dependency: dependencies)
            if (dependency._guid == guid && dependency._type == EAssetDependencyType::kRuntime) return true;
        return false;
    }

    ECS::VfxRuntimeSnapshot Inspect(ECS::VfxSystem &system, const SceneManagement::Scene &scene, ECS::Entity entity)
    {
        ECS::VfxRuntimeSnapshot snapshot;
        String error;
        Require(system.Inspect(scene.GetRegister(), entity, snapshot, error), "VFX runtime inspection should accept a live component entity");
        return snapshot;
    }

    void Advance(SceneManagement::SceneMgr &scene_manager, u32 frame_count, f32 delta_time = 1.0f / 60.0f)
    {
        for (u32 frame = 0u; frame < frame_count; ++frame) scene_manager.LateUpdate(delta_time, 0.0f);
    }

    void RequireSuccessfulPublication(AssetSystem &resources, const Guid &guid, u64 new_seed)
    {
        Require(resources.GetHandle<VfxAsset>(guid).ResolveMutableSnapshot() != nullptr, "registered VFX asset has a typed CPU snapshot");
        const auto handle = resources.GetHandle<VfxAsset>(guid);
        const Ref<const VfxAsset> current = handle.Resolve();
        Require(current != nullptr, "current immutable VFX asset snapshot resolves");
        VfxEffectDesc description = current->GetDescription();
        description._seed = new_seed;
        auto candidate = MakeRef<VfxAsset>(current->Name());
        candidate->SetDescription(std::move(description));
        String error;
        AssetEditPublication publication;
        Require(resources.Authoring().PublishEditedAsset(guid, std::static_pointer_cast<Object>(candidate), resources.Authoring().EditState(guid)._revision, handle.GetRevision(), error,
                                             {}, &publication),
                "VFX description publication commits against both current revisions");
        Require(publication._revision == resources.Authoring().EditState(guid)._revision && publication._snapshot_revision == handle.GetRevision(),
                "published scene VFX snapshot returns its committed editing and registry tokens");
        Require(resources.Authoring().Save(guid), "published VFX description persists through the ordinary asset handler");
        Require(resources.ReloadAsset(guid), "external VFX reload publishes a fresh CPU asset snapshot");
    }
    const Render::VfxCpuEmitterPacket *TrailPacket(const ECS::VfxRenderSnapshotList &snapshots, ECS::Entity entity)
    {
        for (const auto &snapshot: snapshots)
        {
            if (snapshot == nullptr)
                continue;
            for (const auto &packet: snapshot->_emitters)
            {
                if (packet._entity_identity == entity)
                    return &packet;
            }
        }
        return nullptr;
    }

    #include "VfxChildSceneSmoke.h"
    #include "VfxCompositionStressSmoke.h"

    void RunParameterSceneSmoke(AssetSystem &resources, const fs::path &root)
    {
        constexpr f32 kStep = 1.0f / 60.0f;
        VfxEffectDesc description;
        auto &emitter = description._emitters.front();
        emitter._capacity = 8u;
        emitter._duration = 2.0f;
        emitter._emission._rate = 0.0f;
        emitter._emission._bursts = {{0.0f, 2u}};
        emitter._initialize._speed = {0.0f, 0.0f};
        emitter._initialize._lifetime = {2.0f, 2.0f};
        VfxParameterDesc parameter;
        parameter._name = "Size";
        parameter._minimum = 0.0f;
        parameter._maximum = 4.0f;
        parameter._bindings = {{emitter._id, EVfxParameterTarget::kSizeMultiplier}};
        description._parameters = {parameter};
        Require(ValidateVfxEffect(description), "Scene parameter fixture satisfies the production codec");
        auto asset = MakeRef<VfxAsset>("ParameterSceneSmoke");
        asset->SetDescription(description);
        const auto created = resources.Authoring().CreateAndSave("project://Vfx/ParametersScene.alasset", asset);
        Require(created._success, "parameter Scene asset saves through the production handler");
        const Guid guid = created._guid;
        const String canonical = EncodeVfxEffect(description);
        auto scene = MakeRef<SceneManagement::Scene>("ParameterSceneCpu", false);
        auto &manager = SceneManagement::SceneMgr::Get();
        auto *previous = manager.ActiveScene();
        Require(!manager.IsTemporaryScene(), "parameter smoke starts in a dedicated SceneMgr context");
        manager.OpenTemporaryScene(scene);
        auto &registry = scene->GetRegister();
        auto *system = registry.GetSystem<ECS::VfxSystem>();
        const auto add = [&](const char *name)
        {
            const auto entity = scene->AddObject(name);
            auto &component = registry.AddComponent<ECS::VfxComponent>(entity);
            component._asset_guid = guid;
            component._play_on_awake = false;
            return entity;
        };
        const auto value = [](f32 number)
        {
            VfxParameterValue result;
            result._value = Vector4f(number);
            return result;
        };
        const auto first = add("ParameterPrimary"), second = add("ParameterIndependent");
        String error;
        const u64 scene_revision = scene->EditRevision();
        const u64 asset_revision = resources.Authoring().EditState(guid)._revision;
        const u64 snapshot_revision = resources.GetHandle<VfxAsset>(guid).GetRevision();
        Require(system->SetParameter(registry, first, parameter._id, value(2.0f), error), "parameter API can initialize a stopped Scene instance without Play");
        auto runtime = Inspect(*system, *scene, first);
        Require(runtime._available && runtime._state == EVfxInstanceState::kStopped && runtime._parameters.size() == 1u &&
                        runtime._parameters[0]._has_pending && runtime._parameters[0]._value._value.x == 1.0f,
                "runtime snapshot distinguishes pending configuration from active defaults before the owner step");
        Require(!system->SetParameter(registry, first, Guid::Generate(), value(2.0f), error) && error == "parameter_not_found",
                "Scene parameter API rejects a stale parameter identity");
        Require(!system->ClearParameter(registry, ECS::kInvalidEntity, parameter._id, error) && error == "stale_entity",
                "Scene parameter API rejects a stale full entity identity");
        Require(scene->EditRevision() == scene_revision && resources.Authoring().EditState(guid)._revision == asset_revision &&
                        resources.GetHandle<VfxAsset>(guid).GetRevision() == snapshot_revision,
                "queueing runtime parameters never authors Scene/component/asset revisions");
        auto other_scene = MakeRef<SceneManagement::Scene>("ParameterOtherScene", false);
        const auto other_entity = other_scene->AddObject("ForeignTarget");
        other_scene->GetRegister().AddComponent<ECS::VfxComponent>(other_entity)._asset_guid = guid;
        Require(!system->SetParameter(other_scene->GetRegister(), other_entity, parameter._id, value(2.0f), error) && error == "scene_mismatch",
                "parameter APIs cannot cross the owning Scene/Register boundary");
        registry.SetComponentEnabled<ECS::VfxComponent>(second, false);
        Require(!system->SetParameter(registry, second, parameter._id, value(2.0f), error) && error == "vfx_component_disabled",
                "disabled VFX components reject runtime parameter writes");
        registry.SetComponentEnabled<ECS::VfxComponent>(second, true);
        registry.SetComponentEnabled<ECS::TransformComponent>(second, false);
        Require(!system->ClearParameter(registry, second, parameter._id, error) && error == "vfx_transform_missing",
                "disabled Transform components reject runtime parameter writes");
        registry.SetComponentEnabled<ECS::TransformComponent>(second, true);
        Require(system->Control(registry, first, ECS::EVfxPlaybackAction::kPlay, error) &&
                        system->Control(registry, second, ECS::EVfxPlaybackAction::kPlay, error), "two Scene entities start independent same-asset instances");
        manager.LateUpdate(kStep, 0.0f);
        Vector<VfxParticleSample> first_samples, second_samples;
        Require(system->Sample(registry, first, Guid::EmptyGuid(), 16u, first_samples, error) &&
                        system->Sample(registry, second, Guid::EmptyGuid(), 16u, second_samples, error) &&
                        first_samples.size() == 2u && second_samples.size() == 2u && first_samples.front()._size.x == 2.0f &&
                        second_samples.front()._size.x == 1.0f, "Scene runtime overrides commit once and remain independent across consumers");
        const auto borrowed = system->RenderSnapshots();
        Require(system->SetParameter(registry, first, parameter._id, value(3.0f), error), "queue an update against the current Scene instance");
        scene->PrepareForRender();
        runtime = Inspect(*system, *scene, first);
        Require(runtime._parameters[0]._has_pending && runtime._parameters[0]._value._value.x == 2.0f,
                "zero-clock render preparation does not commit pending parameters");
        Require(system->Control(registry, first, ECS::EVfxPlaybackAction::kPause, error), "Scene parameter fixture pauses");
        manager.LateUpdate(kStep, 0.0f);
        Require(Inspect(*system, *scene, first)._parameters[0]._has_pending &&
                        system->Control(registry, first, ECS::EVfxPlaybackAction::kResume, error), "paused Scene overrides stay pending until Resume");
        manager.LateUpdate(kStep, 0.0f);
        runtime = Inspect(*system, *scene, first);
        Require(runtime._parameters[0]._value._value.x == 3.0f && runtime._parameters[0]._overridden && !runtime._parameters[0]._has_pending,
                "the resumed Scene fixed step commits the queued output snapshot");
        Require(system->ClearParameter(registry, first, parameter._id, error), "Scene ClearParameter queues a default");
        manager.LateUpdate(kStep, 0.0f);
        Require(!Inspect(*system, *scene, first)._parameters[0]._overridden &&
                        system->SetParameter(registry, first, parameter._id, value(2.0f), error), "Scene default clear commits and allows another override");
        manager.LateUpdate(kStep, 0.0f);
        Require(system->Control(registry, first, ECS::EVfxPlaybackAction::kRestart, error), "Scene restart retains ephemeral parameter values");
        manager.LateUpdate(kStep, 0.0f);
        Require(Inspect(*system, *scene, first)._parameters[0]._value._value.x == 2.0f &&
                        EncodeVfxEffect(resources.GetHandle<VfxAsset>(guid).Resolve()->GetDescription()) == canonical,
                "runtime restart preserves overrides without mutating the shared asset");
        Require(system->SetParameter(registry, first, parameter._id, value(4.0f), error), "queue a value before external publication");
        RequireSuccessfulPublication(resources, guid, description._seed + 1u);
        manager.LateUpdate(kStep, 0.0f);
        runtime = Inspect(*system, *scene, first);
        Require(runtime._parameters.size() == 1u && !runtime._parameters[0]._overridden && !runtime._parameters[0]._has_pending &&
                        runtime._parameters[0]._value._value.x == 1.0f && runtime._snapshot_revision > snapshot_revision,
                "asset revision rebuild drops both active and queued instance overrides");
        const auto *retired_packet = TrailPacket(*borrowed, first);
        Require(retired_packet != nullptr && retired_packet->_particles.size() == 2u && retired_packet->_particles.front()._size.x == 2.0f,
                "previously borrowed render packets keep their output values across parameter edits and asset publication");

        auto preview_scene = MakeRef<SceneManagement::Scene>("ParameterPinnedPreview", false);
        auto &preview_registry = preview_scene->GetRegister();
        const auto preview_entity = preview_scene->AddObject("PinnedParameterEffect");
        preview_registry.AddComponent<ECS::VfxComponent>(preview_entity)._asset_guid = guid;
        preview_registry.ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
        auto *preview_system = preview_registry.GetSystem<ECS::VfxSystem>();
        VfxSimulationConfig config;
        config._max_steps_per_advance = 1u;
        const auto current = resources.GetHandle<VfxAsset>(guid).Resolve();
        const auto bind_preview = [&]
        {
            return preview_system->BindPreview(preview_registry, preview_entity, current, resources.Authoring().EditState(guid)._revision,
                                                resources.GetHandle<VfxAsset>(guid).GetRevision(), config, false, 0u, error);
        };
        Require(bind_preview() && preview_system->SetParameter(preview_registry, preview_entity, parameter._id, value(3.0f), error) &&
                        preview_system->StepPreview(preview_entity, 1u, 1u, error), "pinned Preview uses the same parameter API and step-boundary commit");
        preview_scene->PrepareForRender();
        ECS::VfxRuntimeSnapshot preview_state;
        Require(preview_system->Inspect(preview_registry, preview_entity, preview_state, error) && preview_state._parameters[0]._overridden &&
                        preview_state._parameters[0]._value._value.x == 3.0f && bind_preview() &&
                        preview_system->Inspect(preview_registry, preview_entity, preview_state, error) && !preview_state._parameters[0]._overridden &&
                        preview_state._parameters[0]._value._value.x == 1.0f, "new Preview binding discards ephemeral overrides rather than copying old state");
        scene->RemoveObject(second);
        Require(!system->SetParameter(registry, second, parameter._id, value(2.0f), error) && error == "stale_entity",
                "pending-delete Scene targets reject parameter access before the deletion queue is flushed");
        manager.LateUpdate(kStep, 0.0f);
        Require(!system->SetParameter(registry, second, parameter._id, value(2.0f), error) && error == "stale_entity",
                "destroyed Scene targets safely reject parameter access");
        manager.CloseTemporaryScene();
        Require(manager.ActiveScene() == previous, "parameter smoke restores the SceneMgr owner");
        SceneManagement::SceneShutdownContext shutdown;
        preview_scene->Shutdown(shutdown);
        other_scene->Shutdown(shutdown);
        scene->Shutdown(shutdown);
        std::ofstream report(root / "VfxParameterSceneSmoke-report.json", std::ios::binary);
        report << "{\"status\":\"PASS\",\"cpu_only\":true,\"pending_owner_steps\":true,\"same_asset_isolation\":true,"
                  "\"runtime_revisions_unchanged\":true,\"revision_rebind_drops_overrides\":true,\"pinned_preview\":true,"
                  "\"stale_disabled_cross_scene_guards\":true,\"immutable_packets\":true}";
        Require(report.good(), "parameter Scene report is stored in the isolated task directory");
    }

    void RunTrailSceneSmoke(AssetSystem &resources, const fs::path &root)
    {
        constexpr f32 kStep = 1.0f / 60.0f;
        VfxEffectDesc description;
        auto &emitter = description._emitters.front();
        emitter._name = "SceneTrajectoryOnly";
        emitter._capacity = 4u;
        emitter._duration = 5.0f;
        emitter._loop = true;
        emitter._emission._rate = 0.0f;
        emitter._initialize._speed = {0.0f, 0.0f};
        auto &renderer = emitter._renderers.front();
        renderer._type = EVfxRendererType::kTrail;
        renderer._trail._max_points = 8u;
        renderer._trail._point_lifetime = 0.15f;
        renderer._trail._min_distance = 0.0f;
        renderer._trail._sample_interval = kStep;
        renderer._trail._width = 0.2f;
        VfxCodecResult validation;
        Require(ValidateVfxEffect(description, &validation), "Trail Scene fixture satisfies the production codec");
        auto asset = MakeRef<VfxAsset>("TrailSceneSmoke");
        asset->SetDescription(description);
        const auto saved = resources.Authoring().CreateAndSave("project://Vfx/TrailScene.alasset", asset);
        Require(saved._success && !saved._guid.IsEmpty(), "Trail asset saves through the production handler");
        const Guid guid = saved._guid;
        auto scene = MakeRef<SceneManagement::Scene>("TrailSceneCpu", false);
        auto &scene_manager = SceneManagement::SceneMgr::Get();
        auto *const previous_scene = scene_manager.ActiveScene();
        Require(!scene_manager.IsTemporaryScene(), "dedicated Trail fixture starts without another temporary Scene");
        scene_manager.OpenTemporaryScene(scene);
        Require(scene_manager.ActiveScene() == scene.get(), "public SceneMgr owns the temporary CPU Trail Scene clock");
        auto &registry = scene->GetRegister();
        auto *system = registry.GetSystem<ECS::VfxSystem>();
        Require(system != nullptr && resources.IsCpuOnly(), "CPU Scene owns the production VfxSystem without graphics resources");
        system->SetReservedTrailPointBudget(8u);
        Require(system->ReservedTrailPointBudget() == 8u && system->ReservedTrailPointCount() == 0u, "Scene trail reservation starts empty");
        const auto add = [&](const char *name)
        {
            const auto entity = scene->AddObject(name);
            auto &component = registry.AddComponent<ECS::VfxComponent>(entity);
            component._asset_guid = guid;
            component._play_on_awake = false;
            return entity;
        };
        const auto move = [&](ECS::Entity entity, f32 x)
        {
            auto *transform = registry.GetComponent<ECS::TransformComponent>(entity);
            Require(transform != nullptr, "Scene trajectory has its real entity transform");
            const Vector3f position(x, 0.0f, 0.0f);
            if (transform->GetLocalPosition() != position)
                Require(transform->SetLocalPosition(position), "Scene trajectory changes the real entity transform");
            scene_manager.LateUpdate(kStep, 0.0f);
        };
        String error;
        const ECS::Entity first = add("TrailPrimary");
        Require(system->Control(registry, first, ECS::EVfxPlaybackAction::kPlay, error), "Trail-only Scene playback starts");
        Require(system->ReservedTrailPointCount() == 8u && system->ReservedParticleCount() == 4u, "Scene reserves Trail points separately from particles");
        move(first, 0.0f);
        move(first, 0.25f);
        move(first, 0.5f);
        move(first, 0.75f);
        const auto running = Inspect(*system, *scene, first);
        Require(running._available && running._diagnostics._alive == 0u && running._diagnostics._trail_points >= 3u,
                "Trail-only Scene advances its centerline without spawning particles");
        const auto first_view = system->RenderSnapshots();
        Require(first_view != nullptr, "Trail-only Scene publishes immutable render snapshots");
        const auto *packet = TrailPacket(*first_view, first);
        Require(packet != nullptr && packet->_particles.empty() && packet->_trail_points.size() == 1u && packet->_trail_points.front().size() >= 3u,
                "Trail-only packet retains its renderer-aligned centerline despite an empty particle array");
        const auto points_before = packet->_trail_points.front();
        Require(std::abs(points_before.back()._position.x - 0.75f) < 1.0e-6f &&
                    packet->_bounds._min.x <= points_before.front()._position.x && packet->_bounds._max.x >= 0.75f &&
                    packet->_bounds._min.y <= -0.1f && packet->_bounds._max.y >= 0.1f,
                "Scene transforms and conservative Trail width bounds cross the output boundary");
        const u64 tick = running._diagnostics._tick;
        scene->PrepareForRender();
        const auto second_view = system->RenderSnapshots();
        scene->PrepareForRender();
        const auto third_view = system->RenderSnapshots();
        Require(second_view && third_view && PacketTick(*second_view, first) == tick && PacketTick(*third_view, first) == tick &&
                    Inspect(*system, *scene, first)._diagnostics._tick == tick && packet->_trail_points.front().size() == points_before.size(),
                "independent snapshot readers and repeated zero-clock render preparation never resample or simulate Trail points");
        const auto clone = std::dynamic_pointer_cast<ECS::VfxSystem>(system->Clone());
        Require(clone && clone->ReservedTrailPointBudget() == 8u && clone->ReservedTrailPointCount() == 0u &&
                    clone->ReservedParticleCount() == 0u && clone->RenderSnapshots()->empty(),
                "cloned System keeps budgets and starts with no live reservations");
        const ECS::Entity rejected = add("TrailOverBudget");
        const u64 bytes_before_reject = running._diagnostics._trail_allocated_bytes;
        error.clear();
        Require(!system->Control(registry, rejected, ECS::EVfxPlaybackAction::kPlay, error) && error == "vfx_budget_exceeded",
                "second Trail instance exceeding the Scene point budget is rejected");
        const auto rejected_runtime = Inspect(*system, *scene, rejected);
        Require(!rejected_runtime._available && rejected_runtime._error_code == "vfx_budget_exceeded" &&
                    system->ReservedTrailPointCount() == 8u && system->ReservedParticleCount() == 4u &&
                    Inspect(*system, *scene, first)._diagnostics._trail_allocated_bytes == bytes_before_reject,
                "budget rejection does not reserve or allocate another Trail ring");
        registry.RemoveComponent<ECS::VfxComponent>(rejected);
        scene_manager.LateUpdate(0.0f, 0.0f);
        Require(system->Control(registry, first, ECS::EVfxPlaybackAction::kPause, error), "Scene Trail pauses through shared control");
        move(first, 1.0f);
        const auto paused = Inspect(*system, *scene, first);
        Require(paused._state == EVfxInstanceState::kPaused && paused._diagnostics._tick == tick &&
                    paused._diagnostics._trail_points == running._diagnostics._trail_points, "paused Scene Trail neither samples nor ages");
        Require(system->Control(registry, first, ECS::EVfxPlaybackAction::kResume, error), "Scene Trail resumes");
        Require(system->Control(registry, first, ECS::EVfxPlaybackAction::kStopEmitting, error), "Scene Trail stops sampling");
        Require(Inspect(*system, *scene, first)._state == EVfxInstanceState::kDraining,
                "particle-free Trail remains Draining while retained centerline points are alive");
        for (u32 frame = 0u; frame < 15u; ++frame)
            scene_manager.LateUpdate(kStep, 0.0f);
        const auto finished = Inspect(*system, *scene, first);
        Require(finished._state == EVfxInstanceState::kFinished && finished._diagnostics._trail_points == 0u &&
                    finished._diagnostics._alive == 0u, "Scene Trail finishes only after centerline drain completes");
        Require(system->Control(registry, first, ECS::EVfxPlaybackAction::kRestart, error), "drained Scene Trail restarts");
        move(first, 0.0f);
        move(first, 0.25f);
        const auto before_clear = system->RenderSnapshots();
        Require(before_clear && TrailPacket(*before_clear, first) != nullptr, "restarted Trail republishes a centerline");
        Require(system->Control(registry, first, ECS::EVfxPlaybackAction::kStopAndClear, error), "Scene Trail StopClear succeeds");
        Require(Inspect(*system, *scene, first)._diagnostics._trail_points == 0u &&
                    TrailPacket(*system->RenderSnapshots(), first) == nullptr && system->ReservedTrailPointCount() == 8u,
                "StopClear removes current Trail points/output while retaining its reserved reusable ring");
        Require(packet->_trail_points.front().size() == points_before.size() &&
                    packet->_trail_points.front().back()._position.x == points_before.back()._position.x,
                "retained old Trail packets survive later pause, drain, restart and clear unchanged");
        registry.RemoveComponent<ECS::VfxComponent>(first);
        scene_manager.LateUpdate(0.0f, 0.0f);
        Require(system->ReservedTrailPointCount() == 0u && system->ReservedParticleCount() == 0u,
                "component removal reconciles and releases both Trail and particle reservations");
        const ECS::Entity deleted = add("TrailEntityDelete");
        Require(system->Control(registry, deleted, ECS::EVfxPlaybackAction::kPlay, error), "independent Trail entity starts after capacity is released");
        move(deleted, 0.0f);
        move(deleted, 0.25f);
        const auto before_delete = system->RenderSnapshots();
        Require(system->ReservedTrailPointCount() == 8u && before_delete && TrailPacket(*before_delete, deleted), "deleted fixture has owned Trail output");
        scene->RemoveObject(deleted);
        scene_manager.LateUpdate(kStep, 0.0f);
        scene_manager.LateUpdate(kStep, 0.0f);
        Require(!scene->IsValidEntity(deleted) && system->ReservedTrailPointCount() == 0u &&
                    TrailPacket(*system->RenderSnapshots(), deleted) == nullptr && TrailPacket(*before_delete, deleted) != nullptr,
                "entity destruction releases reservations/current output while prior packets retain copied centerlines");
        const ECS::Entity reset_entity = add("TrailReset");
        Require(system->Control(registry, reset_entity, ECS::EVfxPlaybackAction::kPlay, error), "reset fixture starts");
        move(reset_entity, 0.0f);
        system->Reset();
        Require(system->ReservedTrailPointCount() == 0u && system->ReservedParticleCount() == 0u && system->RenderSnapshots()->empty() &&
                    system->ReservedTrailPointBudget() == 8u, "System Reset releases all live reservations/output and preserves configured budget");
        Require(system->Control(registry, reset_entity, ECS::EVfxPlaybackAction::kPlay, error), "Scene can rebuild a fresh instance after Reset");
        auto preview_scene = MakeRef<SceneManagement::Scene>("TrailPreviewCpu", false);
        auto &preview_registry = preview_scene->GetRegister();
        auto *preview_system = preview_registry.GetSystem<ECS::VfxSystem>();
        const auto preview_entity = preview_scene->AddObject("LinearMotionPreview");
        preview_registry.AddComponent<ECS::VfxComponent>(preview_entity)._asset_guid = guid;
        auto *preview_transform = preview_registry.GetComponent<ECS::TransformComponent>(preview_entity);
        Require(preview_system && preview_transform && preview_transform->SetLocalPosition(Vector3f(2.0f, 0.0f, 0.0f)), "preview has real base transform");
        preview_scene->PrepareForRender();
        VfxSimulationConfig preview_config;
        preview_config._fixed_step = 0.05f;
        preview_config._max_steps_per_advance = 1u;
        const auto asset_handle = resources.GetHandle<VfxAsset>(guid);
        Require(preview_system->BindPreview(preview_registry, preview_entity, asset_handle.Resolve(), resources.Authoring().EditState(guid)._revision,
                                            asset_handle.GetRevision(), preview_config, false, 0u, error),
                "Trail preview binds the same immutable asset/runtime");
        Require(preview_system->StepPreview(preview_entity, 3u, 3u, error, preview_transform->GetWorldMatrix(), Vector3f(2.0f, 0.0f, 0.0f)),
                "bounded preview motion advances at each simulation tick");
        preview_scene->PrepareForRender();
        const auto motion = Inspect(*preview_system, *preview_scene, preview_entity);
        const auto preview_packets = preview_system->RenderSnapshots();
        const auto *motion_packet = preview_packets ? TrailPacket(*preview_packets, preview_entity) : nullptr;
        Require(motion._diagnostics._tick == 3u && motion._diagnostics._alive == 0u && motion_packet && motion_packet->_trail_points.size() == 1u &&
                    !motion_packet->_trail_points.front().empty() &&
                    std::abs(motion_packet->_trail_points.front().back()._position.x - (2.0 + 2.0 * motion._simulation_time)) < 1.0e-6,
                "preview trajectory uses base translation plus velocity times simulation time, without particle simulation");
        const u64 preview_tick = motion._diagnostics._tick;
        preview_scene->PrepareForRender();
        Require(Inspect(*preview_system, *preview_scene, preview_entity)._diagnostics._tick == preview_tick,
                "render-only preview preparation cannot advance the motion path");
        VfxEffectDesc local_description;
        auto &local_emitter = local_description._emitters.front();
        local_emitter._name = "RotatedLocalParticleMotion";
        local_emitter._space = EVfxSimulationSpace::kLocal;
        local_emitter._capacity = 4u;
        local_emitter._duration = 2.0f;
        local_emitter._emission._rate = 0.0f;
        local_emitter._emission._bursts = {{0.0f, 1u}};
        local_emitter._initialize._shape._type = EVfxShape::kPoint;
        local_emitter._initialize._lifetime = {2.0f, 2.0f};
        local_emitter._initialize._speed = {1.0f, 1.0f};
        local_emitter._initialize._direction = Vector3f(0.0f, 1.0f, 0.0f);
        local_emitter._renderers.front()._type = EVfxRendererType::kBillboard;
        auto local_asset = MakeRef<VfxAsset>("LocalParticleMotion");
        local_asset->SetDescription(local_description);
        const auto local_saved = resources.Authoring().CreateAndSave("project://Vfx/LocalParticleMotion.alasset", local_asset);
        Require(local_saved._success, "local-particle Preview regression saves a second production asset");
        const auto local_entity = preview_scene->AddObject("RotatedLocalParticlePreview");
        preview_registry.AddComponent<ECS::VfxComponent>(local_entity)._asset_guid = local_saved._guid;
        auto *local_transform = preview_registry.GetComponent<ECS::TransformComponent>(local_entity);
        // The vector Quaternion API takes degrees. This checks Scene/System motion, not Agent argument conversion.
        Require(local_transform && local_transform->SetLocalPosition(Vector3f(2.0f, 0.0f, 0.0f)) &&
                    local_transform->SetLocalRotation(Quaternion::EulerAngles(Vector3f(0.0f, 0.0f, 90.0f))),
                "local-particle Preview uses a real translated and Z90 Scene transform");
        preview_scene->PrepareForRender();
        const Matrix4x4f local_base_transform = local_transform->GetWorldMatrix();
        const auto local_handle = resources.GetHandle<VfxAsset>(local_saved._guid);
        Require(preview_system->BindPreview(preview_registry, local_entity, local_handle.Resolve(),
                                            resources.Authoring().EditState(local_saved._guid)._revision, local_handle.GetRevision(),
                                            preview_config, false, 0u, error), "local-particle Preview binds through the shared runtime");
        const auto local_sample = [&]()
        {
            Vector<VfxParticleSample> samples;
            Require(preview_system->Sample(preview_registry, local_entity, local_emitter._id, 1u, samples, error, true) && samples.size() == 1u,
                    "local-particle Preview exposes one copied world sample");
            return samples.front();
        };
        const auto require_local_packet = [&](const VfxParticleSample &sample)
        {
            const auto snapshots = preview_system->RenderSnapshots();
            const auto *local_packet = snapshots ? TrailPacket(*snapshots, local_entity) : nullptr;
            Require(local_packet && local_packet->_particles.size() == 1u && local_packet->_particles.front()._position == sample._position,
                    "local-particle render packet and world Sample use the same retained motion transform");
        };
        const auto initial_local = local_sample();
        Require(initial_local._age == 0.0f && std::abs(initial_local._position.x - 2.0f) < 1.0e-6f &&
                    std::abs(initial_local._position.y) < 1.0e-6f, "local zero-time burst begins at the translated base position");
        const auto step_local_preview = [&]()
        {
            Require(preview_system->StepPreview(local_entity, 3u, 3u, error, local_base_transform, Vector3f(2.0f, 0.0f, 0.0f)),
                    "local-particle Preview advances three fixed ticks with world X motion");
            preview_scene->PrepareForRender();
            const auto runtime = Inspect(*preview_system, *preview_scene, local_entity);
            const auto sample = local_sample();
            const f64 expected_x = 2.0 + 2.0 * runtime._simulation_time - sample._age;
            Require(runtime._diagnostics._tick == 3u && sample._age > 0.0f && std::abs(sample._position.x - expected_x) < 1.0e-5 &&
                        std::abs(sample._position.y) < 1.0e-5f && std::abs(sample._position.z) < 1.0e-5f &&
                        std::abs(sample._velocity.x + 1.0f) < 1.0e-5f && std::abs(sample._velocity.y) < 1.0e-5f,
                    "world X motion is independent of the Z90 rotation of local +Y particle velocity");
            require_local_packet(sample);
            return sample;
        };
        const auto stepped_local = step_local_preview();
        preview_scene->PrepareForRender();
        preview_scene->PrepareForRender();
        const auto repeated_local = local_sample();
        Require(repeated_local._position == stepped_local._position && repeated_local._age == stepped_local._age &&
                    Inspect(*preview_system, *preview_scene, local_entity)._diagnostics._tick == 3u,
                "zero-clock render preparation retains local-particle motion instead of resetting to the entity base transform");
        require_local_packet(repeated_local);
        Require(preview_system->RestartPreview(preview_registry, local_entity, error), "local-particle Preview restarts at its real base transform");
        preview_scene->PrepareForRender();
        const auto restarted_local = local_sample();
        Require(Inspect(*preview_system, *preview_scene, local_entity)._diagnostics._tick == 0u && restarted_local._age == 0.0f &&
                    std::abs(restarted_local._position.x - 2.0f) < 1.0e-6f && std::abs(restarted_local._position.y) < 1.0e-6f,
                "Preview Restart clears cached motion and restores the base zero-time burst");
        require_local_packet(restarted_local);
        const auto replayed_local = step_local_preview();
        Require(replayed_local._position == stepped_local._position && replayed_local._age == stepped_local._age &&
                    replayed_local._velocity == stepped_local._velocity, "replaying the same rotated local-particle Preview reproduces world output");
        scene_manager.CloseTemporaryScene();
        Require(scene_manager.ActiveScene() == previous_scene && !scene_manager.IsTemporaryScene(),
                "closing the temporary CPU fixture restores SceneMgr ownership before explicit Scene shutdown");
        SceneManagement::SceneShutdownContext shutdown;
        preview_scene->Shutdown(shutdown);
        scene->Shutdown(shutdown);
        Require(preview_system->ReservedTrailPointCount() == 0u && system->ReservedTrailPointCount() == 0u &&
                    preview_system->RenderSnapshots()->empty() && system->RenderSnapshots()->empty(), "Scene shutdown releases Trail reservation owners");
        std::ofstream report(root / "VfxTrailSceneSmoke-report.json", std::ios::binary);
        report << "{\"status\":\"PASS\",\"cpu_only\":true,\"trail_only_publication\":true,\"scene_budget\":true,"
                  "\"zero_clock_readers\":true,\"drain_clear_remove_destroy_reset_shutdown\":true,\"linear_preview_motion\":true,"
                  "\"local_particle_preview_cached_motion\":true,\"direct_scene_quaternion_90_degrees\":true,"
                  "\"agent_rotation_conversion\":\"NOT_COVERED_BY_THIS_TEST\","
                  "\"stop_clear_reserve_policy\":\"retained until owner release\"}";
        Require(report.good(), "Trail Scene report is stored in the isolated task directory");
    }
}

int main(int argc, char **argv)
{
    bool log_started = false;
    bool allocator_started = false;
    bool time_started = false;
    bool jobs_started = false;
    bool resources_started = false;
    bool scene_manager_started = false;
    Ref<SceneManagement::Scene> scene;
    auto cleanup = [&]()
    {
        if (scene_manager_started)
        {
            auto &manager = SceneManagement::SceneMgr::Get();
            if (manager.IsPlaying()) manager.ExitPlayMode();
            if (manager.IsSimulating()) manager.ExitSimulateMode();
            if (manager.IsTemporaryScene()) manager.CloseTemporaryScene();
            scene.reset();
            SceneManagement::SceneMgr::Shutdown();
            scene_manager_started = false;
        }
        else
            scene.reset();
        if (resources_started)
        {
            AssetSystem::Get().BeginShutdown();
            AssetSystem::Get().Drain();
            AssetSystem::Get().ReleaseRuntimeResources();
            AssetSystem::Shutdown();
            resources_started = false;
        }
        Core::ThreadPool::Shutdown();
        if (jobs_started)
        {
            JobSystem::Shutdown();
            jobs_started = false;
        }
        if (time_started)
        {
            TimeMgr::Get().Finalize();
            TimeMgr::Shutdown();
            time_started = false;
        }
        if (allocator_started)
        {
            Allocator::Shutdown();
            allocator_started = false;
        }
        if (log_started)
        {
            LogMgr::Shutdown();
            log_started = false;
        }
    };
    int result = 0;
    try
    {
        const bool trail_only = argc == 3 && StringView(argv[2]) == "--trail-only";
        const bool parameters_only = argc == 3 && StringView(argv[2]) == "--parameters-only";
        const bool children_only = argc == 3 && StringView(argv[2]) == "--children-only";
        const bool composition_only = argc == 3 && StringView(argv[2]) == "--composition-only";
        if (argc != 2 && !trail_only && !parameters_only && !children_only && !composition_only)
            throw std::runtime_error("usage: VfxSceneSmoke <fresh-isolated-project-root> [--trail-only|--parameters-only|--children-only|--composition-only]");
        const fs::path root = fs::absolute(argv[1]).lexically_normal();
        const fs::path artifact_root = root.generic_string().find("AssetSystemStreaming_M5_20261205_01") != String::npos ||
            root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/AssetSystemStreaming_MainMerge_20261206_01/")
            ? fs::path(L"F:/AiluEngine/TestArtifacts") : fs::path(L"F:/AiluEngine/TestArtifacts/VFX");
        Require(IsUnderArtifactRoot(root, artifact_root),
                "fixture root must stay under the dedicated VFX milestone, AssetSystemStreaming M5 or exact MainMerge artifact path");
        Require(!fs::exists(root), "each VfxSceneSmoke run requires a fresh fixture root");
        fs::create_directories(root / "Engine");
        fs::create_directories(root / "project" / "Assets");
        fs::create_directories(root / "project" / "Library");
        fs::create_directories(root / "project" / "Assets" / "Scenes");
        std::ofstream(root / "Engine" / "assetdb.alasset", std::ios::binary) << "{\"assets\":[]}";
        fs::current_path(root);

        LogMgr::Init();
        log_started = true;
        Allocator::Init();
        allocator_started = true;
        TimeMgr::Init();
        Enum::InitTypeInfo();
        Core::ThreadPool::Init(4u, "AssetSmokeBackground");
        JobSystem::Init(2u);
        jobs_started = true;
        Require(TimeMgr::Get().Initialize() == 0, "TimeMgr initializes for CPU scene ticks");
        time_started = true;
        AssetSystem::Init();
        resources_started = true;
        AssetSystemInitConfig resource_config;
        resource_config._engine_root = root / "Engine";
        resource_config._project_root = root / "project";
        resource_config._project_asset_root = root / "project" / "Assets";
        resource_config._project_library_root = root / "project" / "Library";
        resource_config._project_database_path = root / "project" / "Library" / "AssetDatabase.json";
        resource_config._cache_root = resource_config._project_library_root;
        resource_config._mount_project = true;
        resource_config._mount_editor = false;
        resource_config._cpu_only = true;
        resource_config._validate_builtin_roots = true;
        Require(AssetSystem::Get().Initialize(resource_config) == 0 && AssetSystem::Get().IsCpuOnly(),
                "CPU-only AssetSystem mounts an isolated project and Engine asset root");
        SceneManagement::SceneMgr::Init();
        scene_manager_started = true;

        AssetSystem &resources = AssetSystem::Get();
        if (composition_only)
        {
            CompositionStressSmoke::Run(resources, root);
            cleanup();
            std::cout << "VfxCompositionStressSmoke PASS\n";
            return 0;
        }
        if (children_only)
        {
            ChildSceneSmoke::Run(resources, root);
            cleanup();
            std::cout << "VfxChildSceneSmoke PASS\n";
            return 0;
        }
        if (parameters_only)
        {
            RunParameterSceneSmoke(resources, root);
            cleanup();
            std::cout << "VfxParameterSceneSmoke PASS\n";
            return 0;
        }
        if (trail_only)
        {
            RunTrailSceneSmoke(resources, root);
            cleanup();
            std::cout << "VfxTrailSceneSmoke PASS\n";
            return 0;
        }
        const String main_vfx_uri = "project://Vfx/Fountain.alasset";
        auto main_vfx_object = MakeRef<VfxAsset>("Fountain");
        main_vfx_object->SetDescription(*MakeDescription(true, 60.0f, 0.5f, 64u, true));
        const Guid main_emitter_guid = main_vfx_object->GetDescription()._emitters[0]._id;
        const AssetOperationResult main_vfx_created = resources.Authoring().CreateAndSave(main_vfx_uri, main_vfx_object);
        Require(main_vfx_created._success && !main_vfx_created._guid.IsEmpty(), "CPU fountain VfxAsset is saved through its production handler");
        const Guid main_vfx_guid = main_vfx_created._guid;

        const String auto_vfx_uri = "project://Vfx/OneShot.alasset";
        auto auto_vfx_object = MakeRef<VfxAsset>("OneShot");
        auto_vfx_object->SetDescription(*MakeDescription(false, 0.0f, 0.05f, 4u, true));
        const AssetOperationResult auto_vfx_created = resources.Authoring().CreateAndSave(auto_vfx_uri, auto_vfx_object);
        Require(auto_vfx_created._success && !auto_vfx_created._guid.IsEmpty(), "CPU one-shot VfxAsset is saved through its production handler");
        const Guid auto_vfx_guid = auto_vfx_created._guid;

        auto disabled_emitter_description = MakeRef<VfxEffectDesc>(*MakeDescription(false, 0.0f, 0.05f, 4u, false));
        disabled_emitter_description->_emitters[0]._enabled = false;
        VfxCodecResult disabled_emitter_validation;
        Require(ValidateVfxEffect(*disabled_emitter_description, &disabled_emitter_validation),
                "all-disabled-emitter fixture remains valid under the production VFX codec");
        const String disabled_emitter_uri = "project://Vfx/DisabledEmitter.alasset";
        auto disabled_emitter_object = MakeRef<VfxAsset>("DisabledEmitter");
        disabled_emitter_object->SetDescription(*disabled_emitter_description);
        const AssetOperationResult disabled_emitter_created = resources.Authoring().CreateAndSave(disabled_emitter_uri, disabled_emitter_object);
        Require(disabled_emitter_created._success && !disabled_emitter_created._guid.IsEmpty(),
                "CPU all-disabled-emitter VfxAsset is saved through its production handler");
        const Guid disabled_emitter_guid = disabled_emitter_created._guid;

        const String scene_uri = "project://Scenes/VfxRuntime.almap";
        auto authored_scene = MakeRef<SceneManagement::Scene>("VfxRuntime", false);
        const ECS::Entity main_entity = authored_scene->AddObject("Fountain");
        const Guid main_entity_guid = authored_scene->GetEntityGuid(main_entity);
        auto &main_component = authored_scene->GetRegister().AddComponent<ECS::VfxComponent>(main_entity);
        main_component._asset_guid = main_vfx_guid;
        main_component._seed_override = 901u;
        main_component._has_seed_override = true;
        main_component._play_on_awake = true;
        main_component._playback_speed = 1.0f;
        main_component._visible = true;

        const ECS::Entity disabled_entity = authored_scene->AddObject("DisabledVfx");
        const Guid disabled_entity_guid = authored_scene->GetEntityGuid(disabled_entity);
        auto &disabled_component = authored_scene->GetRegister().AddComponent<ECS::VfxComponent>(disabled_entity);
        disabled_component._asset_guid = main_vfx_guid;
        disabled_component._seed_override = 7u;
        disabled_component._has_seed_override = true;
        disabled_component._play_on_awake = true;
        disabled_component._playback_speed = 0.75f;
        authored_scene->GetRegister().SetComponentEnabled<ECS::VfxComponent>(disabled_entity, false);

        const ECS::Entity auto_destroy_entity = authored_scene->AddObject("OneShotVfx");
        const Guid auto_destroy_entity_guid = authored_scene->GetEntityGuid(auto_destroy_entity);
        auto &auto_destroy_component = authored_scene->GetRegister().AddComponent<ECS::VfxComponent>(auto_destroy_entity);
        auto_destroy_component._asset_guid = auto_vfx_guid;
        auto_destroy_component._play_on_awake = true;
        auto_destroy_component._auto_destroy = true;

        const ECS::Entity disabled_emitter_entity = authored_scene->AddObject("DisabledEmitterAutoDestroy");
        const Guid disabled_emitter_entity_guid = authored_scene->GetEntityGuid(disabled_emitter_entity);
        auto &disabled_emitter_component = authored_scene->GetRegister().AddComponent<ECS::VfxComponent>(disabled_emitter_entity);
        disabled_emitter_component._asset_guid = disabled_emitter_guid;
        disabled_emitter_component._play_on_awake = true;
        disabled_emitter_component._auto_destroy = true;

        auto authored_document = MakeRef<SceneAssetDocument>();
        Require(SceneManagement::EntitySerializer::BuildSceneDocument(*authored_scene, *authored_document), "capture explicit VFX Scene instance");
        const AssetOperationResult scene_created = resources.Authoring().CreateAndSave(scene_uri, authored_document);
        Require(scene_created._success && !scene_created._guid.IsEmpty(), "SceneAssetHandler saves persistent VFX components");
        const Guid scene_asset = scene_created._guid;
        const Guid scene_guid = scene_asset;
        Require(resources.ReloadAsset(scene_asset), "CPU-only SceneAssetHandler reloads the saved scene from disk");
        SceneManagement::SceneMgr &scene_manager = SceneManagement::SceneMgr::Get();
        scene = scene_manager.OpenScene(scene_uri);
        bool has_transform_system = false;
        bool has_render_data_system = false;
        u32 cpu_scene_system_count = 0u;
        if (scene != nullptr)
            for (const Ref<ECS::System> &system: scene->GetRegister().SystemView())
            {
                if (system == nullptr) continue;
                ++cpu_scene_system_count;
                has_transform_system = has_transform_system || system->GetPhase() == ECS::ESystemPhase::kTransform;
                has_render_data_system = has_render_data_system || system->GetPhase() == ECS::ESystemPhase::kRenderData;
            }
        Require(scene != nullptr && scene->AssetGuid() == scene_guid && has_transform_system &&
                    scene->GetRegister().GetSystem<ECS::VfxSystem>() != nullptr && !has_render_data_system && cpu_scene_system_count == 2u,
                "CPU scene load owns Transform and VFX systems and skips graphics-phase systems/resources");
        Require(scene->FindEntity(main_entity_guid) != ECS::kInvalidEntity &&
                    scene->FindEntity(disabled_entity_guid) != ECS::kInvalidEntity &&
                    scene->FindEntity(auto_destroy_entity_guid) != ECS::kInvalidEntity &&
                    scene->FindEntity(disabled_emitter_entity_guid) != ECS::kInvalidEntity,
                "scene asset reload restores persistent entity GUIDs");
        const ECS::Entity loaded_main_entity = scene->FindEntity(main_entity_guid);
        const ECS::Entity loaded_disabled_entity = scene->FindEntity(disabled_entity_guid);
        const ECS::Entity loaded_auto_destroy_entity = scene->FindEntity(auto_destroy_entity_guid);
        const ECS::Entity loaded_disabled_emitter_entity = scene->FindEntity(disabled_emitter_entity_guid);
        const auto *loaded_main_component = scene->GetRegister().GetComponent<ECS::VfxComponent>(loaded_main_entity);
        const auto *loaded_disabled_component = scene->GetRegister().GetComponent<ECS::VfxComponent>(loaded_disabled_entity);
        const auto *loaded_auto_component = scene->GetRegister().GetComponent<ECS::VfxComponent>(loaded_auto_destroy_entity);
        Require(loaded_main_component != nullptr && loaded_main_component->_asset_guid == main_vfx_guid &&
                    loaded_main_component->_seed_override == 901u && loaded_main_component->_has_seed_override &&
                    loaded_main_component->_play_on_awake && loaded_main_component->_playback_speed == 1.0f && loaded_main_component->_visible,
                "Scene save/reload retains the complete fountain component authoring configuration");
        Require(loaded_disabled_component != nullptr && loaded_disabled_component->_seed_override == 7u &&
                    !scene->GetRegister().IsComponentEnabled<ECS::VfxComponent>(loaded_disabled_entity),
                "Scene save/reload retains disabled-component state and seed configuration");
        Require(loaded_auto_component != nullptr && loaded_auto_component->_asset_guid == auto_vfx_guid && loaded_auto_component->_auto_destroy,
                "Scene save/reload retains one-shot asset identity and explicit auto-destroy policy");

        const AssetHandle<SceneAssetDocument> scene_handle = resources.GetHandle<SceneAssetDocument>(scene_guid);
        const auto header_dependencies = resources.GetAssetRegistry().GetDependencies(scene_handle);
        Require(HasDependency(header_dependencies, main_vfx_guid) && HasDependency(header_dependencies, auto_vfx_guid) &&
                    HasDependency(header_dependencies, disabled_emitter_guid),
                "Scene Header runtime dependency closure includes every referenced VFX asset");
        AssetDocumentHeader persisted_header;
        Require(LoadAssetDocumentHeader((root / "project" / "Assets" / "Scenes" / "VfxRuntime.almap").wstring(), persisted_header) &&
                    HasDependency(persisted_header._dependencies, main_vfx_guid) && HasDependency(persisted_header._dependencies, auto_vfx_guid) &&
                    HasDependency(persisted_header._dependencies, disabled_emitter_guid),
                "on-disk Scene Header persists VFX runtime dependencies");
        const String persisted_scene = ReadFile(root / "project" / "Assets" / "Scenes" / "VfxRuntime.almap");
        rapidjson::Document scene_json;
        scene_json.Parse(persisted_scene.c_str(), persisted_scene.size());
        Require(!scene_json.HasParseError() && scene_json.IsObject() && scene_json.HasMember("_entities") && scene_json["_entities"].IsArray(),
                "saved Scene document parses as an entity document");
        bool persisted_disabled_state = false;
        bool persisted_main_vfx = false;
        for (const rapidjson::Value &entity_document: scene_json["_entities"].GetArray())
        {
            if (!entity_document.IsObject() || !entity_document.HasMember("_entity_guid") || !entity_document["_entity_guid"].IsString()) continue;
            const String entity_guid = entity_document["_entity_guid"].GetString();
            if (entity_guid == main_entity_guid.ToString())
            {
                Require(entity_document.HasMember("_vfx_component") && entity_document["_vfx_component"].IsObject(),
                        "scene row stores the VFX component document under its versioned field name");
                const rapidjson::Value &component_document = entity_document["_vfx_component"];
                Require(component_document.IsObject() && component_document.MemberCount() == 7u &&
                            !component_document.HasMember("_state") && !component_document.HasMember("_tick") &&
                            !component_document.HasMember("_particles"),
                        "serialized VfxComponent contains persistent settings only, with no runtime simulation state");
                persisted_main_vfx = true;
            }
            if (entity_guid == disabled_entity_guid.ToString() && entity_document.HasMember("_disabled_components") &&
                entity_document["_disabled_components"].IsArray())
                for (const rapidjson::Value &disabled_type: entity_document["_disabled_components"].GetArray())
                    if (disabled_type.IsString() && StringView(disabled_type.GetString()) == "VfxComponent") persisted_disabled_state = true;
        }
        Require(persisted_main_vfx && persisted_disabled_state, "scene document explicitly persists component presence and disabled state");
        Require(scene_manager.SaveScene(*scene), "loaded Scene saves again without adding runtime-only values");

        scene_manager.OpenTemporaryScene(scene);
        ECS::VfxSystem *vfx_system = scene->GetRegister().GetSystem<ECS::VfxSystem>();
        Require(vfx_system != nullptr && AssetSystem::Get().IsCpuOnly(), "active CPU scene owns one VfxSystem independent of rendering");
        String error;
        const u64 scene_edit_revision = scene->EditRevision();
        const u64 scene_asset_revision = resources.Authoring().EditState(scene_asset)._revision;
        const u64 main_asset_revision = resources.Authoring().EditState(main_vfx_guid)._revision;
        const u64 main_asset_snapshot_revision = resources.GetHandle<VfxAsset>(main_vfx_guid).GetRevision();
        const auto require_authored_revisions = [&](const char *stage)
        {
            RequireRevision(stage, "Scene.EditRevision", scene_edit_revision, scene->EditRevision());
            RequireRevision(stage, "SceneAsset revision", scene_asset_revision, resources.Authoring().EditState(scene_asset)._revision);
            RequireRevision(stage, "VfxAsset revision", main_asset_revision, resources.Authoring().EditState(main_vfx_guid)._revision);
            RequireRevision(stage, "VfxAsset snapshot revision", main_asset_snapshot_revision,
                            resources.GetHandle<VfxAsset>(main_vfx_guid).GetRevision());
        };

        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        Require(!Inspect(*vfx_system, *scene, loaded_main_entity)._available,
                "PlayOnAwake does not step or allocate particles while the active Scene remains in Edit mode");
        Require(!Inspect(*vfx_system, *scene, loaded_disabled_entity)._available,
                "disabled VfxComponent does not allocate a runtime instance during Edit mode");

        auto preview_asset = MakeRef<VfxAsset>("PinnedPreview");
        VfxEffectDesc preview_description = *MakeDescription(true, 0.0f, 1.0f, 8u, true);
        VfxEmitterDesc preview_emitter = preview_description._emitters.front();
        preview_emitter._id = Guid::Generate();
        preview_emitter._name = "PreviewSecondEmitter";
        preview_description._emitters.front()._name = "PreviewFirstEmitter";
        preview_description._emitters.push_back(preview_emitter);
        preview_asset->SetDescription(std::move(preview_description));
        auto preview_scene = MakeRef<SceneManagement::Scene>("VfxPreview", false);
        ECS::VfxSystem *preview_system = preview_scene->GetRegister().GetSystem<ECS::VfxSystem>();
        Require(preview_system != nullptr, "isolated preview Scene owns a VfxSystem");
        const ECS::Entity preview_entity = preview_scene->AddObject("PinnedPreview");
        preview_scene->GetRegister().AddComponent<ECS::VfxComponent>(preview_entity)._asset_guid = main_vfx_guid;
        VfxSimulationConfig preview_config;
        preview_config._fixed_step = 0.05f;
        preview_config._max_steps_per_advance = 1u;
        ECS::TransformComponent *preview_transform = preview_scene->GetRegister().GetComponent<ECS::TransformComponent>(preview_entity);
        Require(preview_transform != nullptr && preview_transform->SetLocalPosition(Vector3f(5.0f, 0.0f, 0.0f)),
                "preview fixture applies a nonidentity emitter transform");
        const u64 preview_prepare_revision = preview_scene->EditRevision();
        const u64 authored_scene_revision_before_prepare = scene->EditRevision();
        Render::Camera *const main_camera_before_prepare = Render::Camera::sMain;
        Render::Camera *const current_camera_before_prepare = Render::Camera::sCurrent;
        preview_scene->PrepareForRender();
        Require(scene_manager.ActiveScene() == scene.get() && scene->EditRevision() == authored_scene_revision_before_prepare &&
                    preview_scene->EditRevision() == preview_prepare_revision &&
                    Render::Camera::sMain == main_camera_before_prepare && Render::Camera::sCurrent == current_camera_before_prepare,
                "isolated preview preparation leaves the active authored Scene and global camera bindings unchanged");
        Require(preview_system->BindPreview(preview_scene->GetRegister(), preview_entity,
                                        std::static_pointer_cast<const VfxAsset>(preview_asset),
                                        main_asset_revision, main_asset_snapshot_revision, preview_config, false, 0u, error),
                "preview binds the caller-pinned asset snapshot and fixed step");
        ECS::VfxRuntimeSnapshot preview_runtime = Inspect(*preview_system, *preview_scene, preview_entity);
        Require(preview_runtime._available && preview_runtime._state == EVfxInstanceState::kPaused &&
                    preview_runtime._diagnostics._tick == 0u && preview_runtime._diagnostics._alive == 4u &&
                    preview_runtime._asset_revision == main_asset_revision && preview_runtime._snapshot_revision == main_asset_snapshot_revision,
                "preview begins paused with both zero-time bursts, pinned revision and no tick advance");
        const Ref<const VfxAsset> disabled_preview_asset =
                resources.GetHandle<VfxAsset>(disabled_emitter_guid).Resolve();
        const u64 disabled_preview_revision = resources.Authoring().EditState(disabled_emitter_guid)._revision;
        const u64 disabled_preview_snapshot_revision =
                resources.GetHandle<VfxAsset>(disabled_emitter_guid).GetRevision();
        preview_scene->GetRegister().GetComponent<ECS::VfxComponent>(preview_entity)->_asset_guid = disabled_emitter_guid;
        Require(disabled_preview_asset != nullptr &&
                    preview_system->BindPreview(preview_scene->GetRegister(), preview_entity, disabled_preview_asset,
                                                disabled_preview_revision, disabled_preview_snapshot_revision, preview_config, false,
                                                0u, error),
                "preview accepts a registered asset whose emitters are all disabled");
        const ECS::VfxRuntimeSnapshot all_disabled_preview = Inspect(*preview_system, *preview_scene, preview_entity);
        const Ref<const ECS::VfxRenderSnapshotList> all_disabled_packets = preview_system->RenderSnapshots();
        Require(all_disabled_preview._available && all_disabled_preview._state == EVfxInstanceState::kFinished &&
                    all_disabled_preview._diagnostics._tick == 0u && all_disabled_preview._diagnostics._alive == 0u &&
                    all_disabled_packets != nullptr && !HasParticleEntity(*all_disabled_packets, preview_entity),
                "all-disabled preview remains Finished at tick zero and publishes no particle packet");
        preview_scene->GetRegister().GetComponent<ECS::VfxComponent>(preview_entity)->_asset_guid = main_vfx_guid;
        Require(preview_system->BindPreview(preview_scene->GetRegister(), preview_entity,
                                        std::static_pointer_cast<const VfxAsset>(preview_asset), main_asset_revision,
                                        main_asset_snapshot_revision, preview_config, false, 0u, error),
                "preview can rebind after an all-disabled asset without retaining its empty runtime state");
        preview_scene->GetRegister().GetComponent<ECS::VfxComponent>(preview_entity)->_asset_guid = auto_vfx_guid;
        const u64 preview_rebind_revision = preview_scene->EditRevision();
        const u64 authored_scene_revision_before_rebind = scene->EditRevision();
        Render::Camera *const main_camera_before_rebind = Render::Camera::sMain;
        Render::Camera *const current_camera_before_rebind = Render::Camera::sCurrent;
        preview_scene->PrepareForRender();
        Require(scene_manager.ActiveScene() == scene.get() && scene->EditRevision() == authored_scene_revision_before_rebind &&
                    preview_scene->EditRevision() == preview_rebind_revision &&
                    Render::Camera::sMain == main_camera_before_rebind && Render::Camera::sCurrent == current_camera_before_rebind,
                "preview owner reconciliation leaves the active authored Scene and global camera state unchanged");
        preview_runtime = Inspect(*preview_system, *preview_scene, preview_entity);
        Require(preview_runtime._asset_guid == main_vfx_guid && preview_runtime._snapshot_revision == main_asset_snapshot_revision &&
                    preview_runtime._diagnostics._tick == 0u,
                "pinned preview does not resolve a changed component GUID or advance during owner reconciliation");
        VfxParticleObservation preview_observation;
        Require(preview_system->Observe(preview_scene->GetRegister(), preview_entity, Guid::EmptyGuid(), preview_observation, error) &&
                    preview_observation._available && preview_observation._sampled == 4u && preview_observation._position_min.x >= 4.9f,
                "zero-time preview particles use the current nonidentity world transform");
        Require(preview_system->StepPreview(preview_entity, 2u, 2u, error), "preview advances exactly the requested bounded steps");
        preview_runtime = Inspect(*preview_system, *preview_scene, preview_entity);
        Require(preview_runtime._diagnostics._tick == 2u && std::abs(preview_runtime._simulation_time - 0.1) < 1e-6 &&
                    preview_runtime._diagnostics._alive == 4u,
                "preview fixed step controls simulation time while preserving emitted particles");
        Require(preview_system->RestartPreview(preview_scene->GetRegister(), preview_entity, error), "preview restart resets and re-emits time-zero bursts");
        preview_runtime = Inspect(*preview_system, *preview_scene, preview_entity);
        Require(preview_runtime._state == EVfxInstanceState::kPaused && preview_runtime._diagnostics._tick == 0u &&
                    preview_runtime._diagnostics._alive == 4u,
                "preview restart returns to paused tick zero without duplicating later updates");
        const u64 preview_spawned_before_filter = preview_runtime._diagnostics._spawned;
        preview_scene->PrepareForRender();
        Require(preview_system->SetPreviewRendererFilter(preview_entity, {preview_emitter._id}, error),
                "preview renderer filter accepts an emitter from the pinned asset");
        preview_scene->PrepareForRender();
        const Ref<const ECS::VfxRenderSnapshotList> filtered_preview = preview_system->RenderSnapshots();
        Require(filtered_preview != nullptr && filtered_preview->size() == 1u && (*filtered_preview)[0]->_emitters.size() == 1u &&
                    (*filtered_preview)[0]->_emitters[0]._emitter_id == preview_emitter._id &&
                    Inspect(*preview_system, *preview_scene, preview_entity)._diagnostics._spawned == preview_spawned_before_filter,
                "render-only emitter filter does not alter simulation counters");
        Require(preview_system->SetPreviewRendererFilter(preview_entity, {}, error), "empty preview filter restores all render emitters");
        preview_scene->PrepareForRender();
        const Ref<const ECS::VfxRenderSnapshotList> unfiltered_preview = preview_system->RenderSnapshots();
        Require(unfiltered_preview != nullptr && (*unfiltered_preview)[0]->_emitters.size() == 2u,
                "clearing preview filter republishes every emitter packet");
        require_authored_revisions("Edit-mode PlayOnAwake idle ticks");
        const u64 explicit_play_revision = scene->EditRevision();

        scene_manager.EnterPlayMode();
        Require(scene_manager.IsPlaying() && scene_manager.ActiveScene() != scene.get(), "Play mode owns a distinct runtime Scene clone");
        SceneManagement::Scene *runtime_scene = scene_manager.ActiveScene();
        Require(runtime_scene != nullptr && runtime_scene->FindEntity(main_entity_guid) != ECS::kInvalidEntity,
                "runtime Scene clone preserves the main entity's persistent GUID");
        ECS::VfxSystem *runtime_vfx = runtime_scene->GetRegister().GetSystem<ECS::VfxSystem>();
        Require(runtime_vfx != nullptr && !Inspect(*runtime_vfx, *runtime_scene, runtime_scene->FindEntity(main_entity_guid))._available,
                "runtime Scene clone begins with an empty scene-owned simulator state");
        Advance(scene_manager, 1u);
        const ECS::Entity runtime_main_entity = runtime_scene->FindEntity(main_entity_guid);
        const ECS::VfxRuntimeSnapshot awake_first_frame = Inspect(*runtime_vfx, *runtime_scene, runtime_main_entity);
        Require(awake_first_frame._available && awake_first_frame._state == EVfxInstanceState::kPlaying && awake_first_frame._diagnostics._tick == 1u,
                "PlayOnAwake enters one CPU fixed step after the new runtime Scene starts");
        Require(awake_first_frame._asset_guid == main_vfx_guid && awake_first_frame._emitters.size() == 1u &&
                    awake_first_frame._emitters[0]._emitter_id == main_emitter_guid,
                "runtime inspection reports scene-owned asset and per-emitter diagnostics");
        Require(awake_first_frame._asset_revision == main_asset_revision && awake_first_frame._snapshot_revision == main_asset_snapshot_revision &&
                    awake_first_frame._emitters[0]._alive > 0u,
                "PlayOnAwake resolves the registered CPU asset snapshot and records live particles");
        const Ref<const ECS::VfxRenderSnapshotList> runtime_frame_views = runtime_vfx->RenderSnapshots();
        Require(runtime_frame_views != nullptr && HasParticleEntity(*runtime_frame_views, runtime_main_entity),
                "the Scene tick publishes an immutable CPU render snapshot for later Views");
        const u32 runtime_main_particles = ParticleCount(*runtime_frame_views, runtime_main_entity);
        Require(runtime_main_particles > 0u, "the awake runtime render packet contains CPU-generated particles");
        for (u32 view = 0u; view < 4u; ++view)
        {
            const auto view_snapshot = runtime_vfx->RenderSnapshots();
            Require(view_snapshot != nullptr && HasParticleEntity(*view_snapshot, runtime_main_entity),
                    "repeated View snapshot reads see the completed Scene tick");
        }
        const ECS::VfxRuntimeSnapshot after_views = Inspect(*runtime_vfx, *runtime_scene, runtime_main_entity);
        Require(after_views._diagnostics._tick == awake_first_frame._diagnostics._tick &&
                    ParticleCount(*runtime_frame_views, runtime_main_entity) == runtime_main_particles,
                "multiple View reads do not advance simulation or mutate a prior immutable packet");
        Advance(scene_manager, 12u);
        Require(runtime_scene->FindEntity(auto_destroy_entity_guid) == ECS::kInvalidEntity &&
                    runtime_scene->FindEntity(disabled_emitter_entity_guid) == ECS::kInvalidEntity &&
                    scene->FindEntity(auto_destroy_entity_guid) != ECS::kInvalidEntity,
                "one-shot and all-disabled-emitter auto-destroy affect only the runtime Scene clone");
        const ECS::VfxRuntimeSnapshot runtime_main_second = Inspect(*runtime_vfx, *runtime_scene, runtime_main_entity);
        Require(runtime_main_second._state == EVfxInstanceState::kPlaying && runtime_main_second._diagnostics._tick == 13u,
                "zero-View Scene ticks advance once per Scene frame, independently of render snapshot reads");
        scene_manager.ExitPlayMode();
        Require(!scene_manager.IsPlaying() && scene_manager.ActiveScene() == scene.get(), "ExitPlayMode restores the authored source Scene");
        Require(!Inspect(*vfx_system, *scene, loaded_main_entity)._available &&
                    scene->FindEntity(auto_destroy_entity_guid) != ECS::kInvalidEntity,
                "PIE runtime particles and auto-destroy state never copy back into the authored Scene");
        require_authored_revisions("PIE enter, ticks, and exit");

        scene_manager.EnterSimulateMode();
        Require(scene_manager.IsSimulating() && scene_manager.ActiveScene() == scene.get(), "Simulate mode advances the authored Scene instance");
        Advance(scene_manager, 10u);
        const ECS::VfxRuntimeSnapshot simulated = Inspect(*vfx_system, *scene, loaded_main_entity);
        const ECS::VfxRuntimeSnapshot simulated_auto_destroy = Inspect(*vfx_system, *scene, loaded_auto_destroy_entity);
        const ECS::VfxRuntimeSnapshot simulated_disabled_emitter = Inspect(*vfx_system, *scene, loaded_disabled_emitter_entity);
        Require(simulated._available && simulated._state == EVfxInstanceState::kPlaying && simulated._diagnostics._tick == 10u &&
                    simulated_auto_destroy._state == EVfxInstanceState::kFinished &&
                    simulated_disabled_emitter._state == EVfxInstanceState::kFinished &&
                    scene->FindEntity(auto_destroy_entity_guid) == loaded_auto_destroy_entity &&
                    scene->FindEntity(disabled_emitter_entity_guid) == loaded_disabled_emitter_entity,
                "Simulate advances PlayOnAwake but keeps finished AutoDestroy entities in the authored Scene");
        scene_manager.ExitSimulateMode();
        Require(!scene_manager.IsSimulating() && !Inspect(*vfx_system, *scene, loaded_main_entity)._available &&
                    scene->FindEntity(auto_destroy_entity_guid) == loaded_auto_destroy_entity &&
                    scene->FindEntity(disabled_emitter_entity_guid) == loaded_disabled_emitter_entity,
                "ExitSimulateMode resets particles while preserving finished AutoDestroy authored entities");
        require_authored_revisions("Simulate enter, tick, and exit");

        const u64 scene_revision_before_manual_preview = scene->EditRevision();
        const u64 scene_asset_revision_before_manual_preview = resources.Authoring().EditState(scene_asset)._revision;
        Require(vfx_system->Control(scene->GetRegister(), loaded_auto_destroy_entity, ECS::EVfxPlaybackAction::kPlay, error),
                "manual Edit-mode preview can start the authored auto-destroy one-shot after Simulate exits");
        Advance(scene_manager, 10u);
        const ECS::VfxRuntimeSnapshot manual_auto_destroy = Inspect(*vfx_system, *scene, loaded_auto_destroy_entity);
        Require(manual_auto_destroy._state == EVfxInstanceState::kFinished &&
                    scene->FindEntity(auto_destroy_entity_guid) == loaded_auto_destroy_entity &&
                    scene->EditRevision() == scene_revision_before_manual_preview &&
                    resources.Authoring().EditState(scene_asset)._revision == scene_asset_revision_before_manual_preview,
                "manual Edit-mode preview finishes without deleting or dirtying the authored AutoDestroy entity");
        const ECS::Entity stopped_auto_destroy_entity = scene->AddObject("StoppedAutoDestroy");
        scene->GetRegister().AddComponent<ECS::VfxComponent>(stopped_auto_destroy_entity)._asset_guid = auto_vfx_guid;
        scene->GetRegister().GetComponent<ECS::VfxComponent>(stopped_auto_destroy_entity)->_auto_destroy = true;
        const u64 scene_revision_before_stop_clear = scene->EditRevision();
        const u64 scene_asset_revision_before_stop_clear = resources.Authoring().EditState(scene_asset)._revision;
        Require(vfx_system->Control(scene->GetRegister(), stopped_auto_destroy_entity, ECS::EVfxPlaybackAction::kPlay, error) &&
                    vfx_system->Control(scene->GetRegister(), stopped_auto_destroy_entity, ECS::EVfxPlaybackAction::kStopAndClear, error),
                "a manually started AutoDestroy effect can be explicitly stopped and cleared");
        Advance(scene_manager, 10u);
        Require(scene->IsValidEntity(stopped_auto_destroy_entity) &&
                    Inspect(*vfx_system, *scene, stopped_auto_destroy_entity)._state == EVfxInstanceState::kStopped &&
                    scene->EditRevision() == scene_revision_before_stop_clear &&
                    resources.Authoring().EditState(scene_asset)._revision == scene_asset_revision_before_stop_clear,
                "StopAndClear retains the authored AutoDestroy owner without dirtying Scene or asset revisions");

        // A metadata-only row must load through the normal typed handler before the Scene system can start playback.
        Ref<const VfxAsset> retired_asset_snapshot = resources.GetHandle<VfxAsset>(main_vfx_guid).Resolve();
        Require(retired_asset_snapshot != nullptr &&
                    EncodeVfxEffect(retired_asset_snapshot->GetDescription()) == EncodeVfxEffect(main_vfx_object->GetDescription()),
                "the retained immutable VFX snapshot matches its saved source description");
        Require(resources.Database().Find(main_vfx_guid) && resources.GetHandle<VfxAsset>(main_vfx_guid).ResolveMutableSnapshot(),
                "main VFX metadata is registered before the metadata-only reload fixture");
        const u64 scene_revision_before_metadata_resolution = scene->EditRevision();
        const u64 scene_asset_revision_before_metadata_resolution = resources.Authoring().EditState(scene_asset)._revision;
        resources.Unregister(main_vfx_guid);
        Require(resources.Database().Find(main_vfx_guid) && resources.GetHandle<VfxAsset>(main_vfx_guid).ResolveMutableSnapshot().get() == retired_asset_snapshot.get(),
                "ordinary Unregister preserves a VFX asset still required by the prepared Scene dependency owner");
        // This fixture deliberately invalidates the identity to exercise metadata-only reloading; it is not eviction.
        resources.Unregister(main_vfx_guid, true);
        Require(!resources.Database().Find(main_vfx_guid) && !resources.GetHandle<VfxAsset>(main_vfx_guid).ResolveMutableSnapshot(),
                "explicit fixture invalidation removes identity/current while its retired exact snapshot remains owned");
        const auto metadata_asset = resources.Authoring().RegisterDocument(main_vfx_uri, VfxAsset::StaticType());
        Require(metadata_asset._success && !resources.GetHandle<VfxAsset>(main_vfx_guid).ResolveMutableSnapshot() && resources.Database().Find(main_vfx_guid)->_type == VfxAsset::StaticType(),
                "the owning AssetSystem can register a CPU VFX metadata row without an instantiated object");
        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kPlay, error),
                "explicit Edit-mode Play resolves a metadata-only VfxAsset document by GUID");
        Require(resources.Database().Find(main_vfx_guid) && resources.GetHandle<VfxAsset>(main_vfx_guid).ResolveMutableSnapshot(),
                "metadata-only VFX row is populated by the standard CPU asset handler");
        Ref<const VfxAsset> loaded_asset_snapshot = resources.GetHandle<VfxAsset>(main_vfx_guid).Resolve();
        Require(loaded_asset_snapshot != nullptr && loaded_asset_snapshot.get() != retired_asset_snapshot.get() &&
                    EncodeVfxEffect(retired_asset_snapshot->GetDescription()) == EncodeVfxEffect(loaded_asset_snapshot->GetDescription()),
                "metadata-only VFX reload publishes a new immutable object while its previous Ref remains valid");
        RequireRevision("metadata-only resolution", "Scene.EditRevision", scene_revision_before_metadata_resolution, scene->EditRevision());
        RequireRevision("metadata-only resolution", "SceneAsset revision", scene_asset_revision_before_metadata_resolution,
                        resources.Authoring().EditState(scene_asset)._revision);

        const u64 scene_revision_before_controls = scene->EditRevision();
        const u64 scene_asset_revision_before_controls = resources.Authoring().EditState(scene_asset)._revision;
        const u64 vfx_asset_revision_before_controls = resources.Authoring().EditState(main_vfx_guid)._revision;
        const u64 vfx_snapshot_revision_before_controls = resources.GetHandle<VfxAsset>(main_vfx_guid).GetRevision();
        const auto require_scene_revisions = [&](const char *stage, u64 expected_scene_revision, u64 expected_asset_revision)
        {
            RequireRevision(stage, "Scene.EditRevision", expected_scene_revision, scene->EditRevision());
            RequireRevision(stage, "SceneAsset revision", expected_asset_revision, resources.Authoring().EditState(scene_asset)._revision);
        };
        ECS::VfxRuntimeSnapshot main_runtime = Inspect(*vfx_system, *scene, loaded_main_entity);
        Require(main_runtime._available && main_runtime._state == EVfxInstanceState::kPlaying && main_runtime._simulation_time == 0.0,
                "explicit Edit-mode Play creates a separate instance without mutating persistent component fields");
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        main_runtime = Inspect(*vfx_system, *scene, loaded_main_entity);
        Require(main_runtime._state == EVfxInstanceState::kPlaying && main_runtime._diagnostics._tick == 1u &&
                    main_runtime._emitters[0]._spawned > 0u,
                "explicit Edit-mode playback advances once in LateUpdate and emits CPU particles");

        const Ref<const ECS::VfxRenderSnapshotList> borrowed_before_clear = vfx_system->RenderSnapshots();
        Require(borrowed_before_clear != nullptr && HasParticleEntity(*borrowed_before_clear, loaded_main_entity),
                "an active Scene publishes an owned immutable render snapshot");
        const u32 borrowed_particles = ParticleCount(*borrowed_before_clear, loaded_main_entity);
        const u64 borrowed_tick = PacketTick(*borrowed_before_clear, loaded_main_entity);
        for (u32 view = 0u; view < 5u; ++view)
            Require(vfx_system->RenderSnapshots() != nullptr, "zero and repeated View requests read the current immutable scene snapshot");
        Require(Inspect(*vfx_system, *scene, loaded_main_entity)._diagnostics._tick == main_runtime._diagnostics._tick,
                "render snapshot reads never advance the simulation tick");
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        main_runtime = Inspect(*vfx_system, *scene, loaded_main_entity);
        Require(main_runtime._diagnostics._tick == 2u && PacketTick(*borrowed_before_clear, loaded_main_entity) == borrowed_tick &&
                    ParticleCount(*borrowed_before_clear, loaded_main_entity) == borrowed_particles,
                "a zero-View Scene tick advances once while prior render packets remain immutable");
        require_scene_revisions("explicit Play, zero-View ticks, and snapshot reads", scene_revision_before_controls,
                                scene_asset_revision_before_controls);

        const f64 frozen_time = main_runtime._simulation_time;
        const u64 frozen_tick = main_runtime._diagnostics._tick;
        Require(vfx_system->SetPlaybackSpeed(scene->GetRegister(), loaded_main_entity, 0.0f, error),
                "runtime playback speed accepts zero as an explicit frozen clock");
        scene_manager.LateUpdate(1.0f / 30.0f, 0.0f);
        main_runtime = Inspect(*vfx_system, *scene, loaded_main_entity);
        Require(main_runtime._state == EVfxInstanceState::kPlaying && main_runtime._simulation_time == frozen_time &&
                    main_runtime._diagnostics._tick == frozen_tick,
                "speed zero freezes particle time and tick without changing explicit playback state");
        Require(vfx_system->SetPlaybackSpeed(scene->GetRegister(), loaded_main_entity, 2.0f, error),
                "runtime playback speed changes without editing the serialized VfxComponent");
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        main_runtime = Inspect(*vfx_system, *scene, loaded_main_entity);
        Require(main_runtime._state == EVfxInstanceState::kPlaying && main_runtime._simulation_time > frozen_time &&
                    main_runtime._diagnostics._tick > frozen_tick &&
                    scene->GetRegister().GetComponent<ECS::VfxComponent>(loaded_main_entity)->_playback_speed == 1.0f,
                "positive runtime speed resumes CPU steps while preserving authored component speed");
        Require(vfx_system->SetPlaybackSpeed(scene->GetRegister(), loaded_main_entity, 1.25f, error),
                "runtime playback speed can return to the saved component default");

        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kPause, error),
                "Pause is a valid transition from Play");
        main_runtime = Inspect(*vfx_system, *scene, loaded_main_entity);
        const f64 paused_time = main_runtime._simulation_time;
        const u64 paused_tick = main_runtime._diagnostics._tick;
        scene_manager.LateUpdate(1.0f / 30.0f, 0.0f);
        main_runtime = Inspect(*vfx_system, *scene, loaded_main_entity);
        Require(main_runtime._state == EVfxInstanceState::kPaused && main_runtime._simulation_time == paused_time &&
                    main_runtime._diagnostics._tick == paused_tick,
                "Pause preserves instance state and stops the Scene-driven CPU clock");
        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kResume, error),
                "Resume restores the same paused CPU instance");
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        Require(Inspect(*vfx_system, *scene, loaded_main_entity)._diagnostics._tick > paused_tick,
                "Resume advances the same Scene-owned instance");
        require_scene_revisions("speed, pause, and resume controls", scene_revision_before_controls, scene_asset_revision_before_controls);

        Ref<const VfxAsset> old_playing_asset = resources.GetHandle<VfxAsset>(main_vfx_guid).Resolve();
        const String old_playing_description = EncodeVfxEffect(old_playing_asset->GetDescription());
        const Ref<const ECS::VfxRenderSnapshotList> old_playing_render = vfx_system->RenderSnapshots();
        const u64 old_playing_render_tick = PacketTick(*old_playing_render, loaded_main_entity);
        const u32 old_playing_particle_count = ParticleCount(*old_playing_render, loaded_main_entity);
        const ECS::VfxRuntimeSnapshot before_playing_reload = Inspect(*vfx_system, *scene, loaded_main_entity);
        RequireSuccessfulPublication(resources, main_vfx_guid, old_playing_asset->GetDescription()._seed + 1u);
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        const ECS::VfxRuntimeSnapshot after_playing_reload = Inspect(*vfx_system, *scene, loaded_main_entity);
        const Ref<const VfxAsset> current_playing_asset = resources.GetHandle<VfxAsset>(main_vfx_guid).Resolve();
        Require(current_playing_asset != nullptr && current_playing_asset.get() != old_playing_asset.get() &&
                    EncodeVfxEffect(old_playing_asset->GetDescription()) == old_playing_description &&
                    after_playing_reload._state == EVfxInstanceState::kPlaying &&
                    after_playing_reload._asset_revision == resources.Authoring().EditState(main_vfx_guid)._revision &&
                    after_playing_reload._snapshot_revision == resources.GetHandle<VfxAsset>(main_vfx_guid).GetRevision() &&
                    after_playing_reload._snapshot_revision > before_playing_reload._snapshot_revision,
                "Play-time publication/reload restarts from a fresh asset snapshot while preserving Playing");
        Require(old_playing_render != nullptr && !old_playing_render->empty() &&
                    PacketTick(*old_playing_render, loaded_main_entity) == old_playing_render_tick &&
                    ParticleCount(*old_playing_render, loaded_main_entity) == old_playing_particle_count,
                "a render packet borrowed before asset reload remains alive and immutable");
        require_scene_revisions("Playing asset publish/reload", scene_revision_before_controls, scene_asset_revision_before_controls);

        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kPause, error),
                "the playing hot-reloaded instance can pause");
        const ECS::VfxRuntimeSnapshot before_paused_reload = Inspect(*vfx_system, *scene, loaded_main_entity);
        const Ref<const VfxAsset> old_paused_asset = resources.GetHandle<VfxAsset>(main_vfx_guid).Resolve();
        RequireSuccessfulPublication(resources, main_vfx_guid, old_paused_asset->GetDescription()._seed + 1u);
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        const ECS::VfxRuntimeSnapshot after_paused_reload = Inspect(*vfx_system, *scene, loaded_main_entity);
        const Ref<const VfxAsset> current_paused_asset = resources.GetHandle<VfxAsset>(main_vfx_guid).Resolve();
        Require(after_paused_reload._state == EVfxInstanceState::kPaused && after_paused_reload._simulation_time == 0.0f &&
                    after_paused_reload._diagnostics._tick == 0u &&
                    after_paused_reload._snapshot_revision > before_paused_reload._snapshot_revision &&
                    EncodeVfxEffect(old_paused_asset->GetDescription()) != EncodeVfxEffect(current_paused_asset->GetDescription()),
                "Paused state survives asset reload while the new description restarts its clock and the old snapshot stays immutable");
        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kResume, error),
                "the hot-reloaded paused VFX instance can resume");
        require_scene_revisions("Paused asset publish/reload and resume", scene_revision_before_controls,
                                scene_asset_revision_before_controls);

        vfx_system->Reset();
        Require(vfx_system->ReservedParticleCount() == 0u && !Inspect(*vfx_system, *scene, loaded_main_entity)._available,
                "Reset releases finished/stopped preview reservations before the isolated budget fixture");
        vfx_system->SetReservedParticleBudget(127u);
        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kPlay, error),
                "the isolated budget fixture starts exactly one fountain runtime instance");
        Require(vfx_system->ReservedParticleCount() == 64u, "one active fountain reserves its declared particle capacity");
        require_scene_revisions("Reset and isolated budget Play", scene_revision_before_controls, scene_asset_revision_before_controls);
        const u64 scene_revision_before_entity_enable_edits = scene->EditRevision();
        const u64 scene_asset_revision_before_entity_enable_edits = resources.Authoring().EditState(scene_asset)._revision;
        Require(scene->SetEntityEnabled(loaded_main_entity, false), "budget test can disable its main entity through Scene authoring API");
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        Require(vfx_system->ReservedParticleCount() == 0u && !Inspect(*vfx_system, *scene, loaded_main_entity)._available,
                "disabling a VFX entity releases its runtime instance and reserved particle capacity");
        Require(scene->SetEntityEnabled(loaded_main_entity, true), "budget test can re-enable its main entity through Scene authoring API");
        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kPlay, error) &&
                    vfx_system->ReservedParticleCount() == 64u,
                "re-enabled VFX entity reserves budget and starts a fresh instance");
        scene->GetRegister().SetComponentEnabled<ECS::VfxComponent>(loaded_disabled_entity, true);
        error.clear();
        Require(!vfx_system->Control(scene->GetRegister(), loaded_disabled_entity, ECS::EVfxPlaybackAction::kPlay, error) &&
                    error == "vfx_budget_exceeded" && !Inspect(*vfx_system, *scene, loaded_disabled_entity)._available &&
                    vfx_system->ReservedParticleCount() == 64u,
                "a Scene budget below two reservations rejects the second VFX instance with a structured error");
        scene->GetRegister().SetComponentEnabled<ECS::VfxComponent>(loaded_disabled_entity, false);
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        Require(vfx_system->ReservedParticleCount() == 64u,
                "disabled and rejected VFX components do not retain scene particle reservations");
        vfx_system->SetReservedParticleBudget(262144u);
        const u64 scene_revision_after_budget_authoring = scene->EditRevision();
        const u64 scene_asset_revision_after_budget_authoring = resources.Authoring().EditState(scene_asset)._revision;
        Require(scene_revision_after_budget_authoring == scene_revision_before_entity_enable_edits + 2u &&
                    scene_asset_revision_after_budget_authoring > scene_asset_revision_before_entity_enable_edits,
                "the two explicit entity enable edits dirty the authored Scene and its linked asset");

        Advance(scene_manager, 1u);
        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kStopEmitting, error) &&
                    Inspect(*vfx_system, *scene, loaded_main_entity)._state == EVfxInstanceState::kDraining,
                "StopEmitting enters Draining while already spawned particles remain alive");
        Advance(scene_manager, 90u);
        main_runtime = Inspect(*vfx_system, *scene, loaded_main_entity);
        Require(main_runtime._state == EVfxInstanceState::kFinished && main_runtime._diagnostics._alive == 0u,
                "the zero-View Scene clock drains and finishes the effect");
        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kRestart, error),
                "Restart starts a fresh runtime from Finished");
        Advance(scene_manager, 1u);
        const Ref<const ECS::VfxRenderSnapshotList> particles_before_clear = vfx_system->RenderSnapshots();
        Require(particles_before_clear != nullptr && HasParticleEntity(*particles_before_clear, loaded_main_entity) &&
                    ParticleCount(*particles_before_clear, loaded_main_entity) > 0u,
                "restarted fountain publishes live particle output");
        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kStopAndClear, error) &&
                    Inspect(*vfx_system, *scene, loaded_main_entity)._state == EVfxInstanceState::kStopped,
                "StopAndClear immediately empties the instance and enters Stopped");
        const Ref<const ECS::VfxRenderSnapshotList> empty_after_clear = vfx_system->RenderSnapshots();
        Require(empty_after_clear != nullptr && !HasParticleEntity(*empty_after_clear, loaded_main_entity) &&
                    particles_before_clear != empty_after_clear && HasParticleEntity(*particles_before_clear, loaded_main_entity) &&
                    ParticleCount(*particles_before_clear, loaded_main_entity) > 0u,
                "StopAndClear publishes a fresh empty render list without mutating previously borrowed packets");
        Require(vfx_system->Control(scene->GetRegister(), loaded_main_entity, ECS::EVfxPlaybackAction::kRestart, error),
                "Restart starts a cleared instance without changing or reloading its asset");
        Advance(scene_manager, 1u);
        Require(Inspect(*vfx_system, *scene, loaded_main_entity)._state == EVfxInstanceState::kPlaying,
                "a cleared Scene VFX instance can restart through its runtime API");
        const ECS::VfxComponent *main_component_after_controls =
                scene->GetRegister().GetComponent<ECS::VfxComponent>(loaded_main_entity);
        Require(main_component_after_controls != nullptr && main_component_after_controls->_playback_speed == 1.0f &&
                    main_component_after_controls->_seed_override == 901u && main_component_after_controls->_has_seed_override &&
                    resources.Authoring().EditState(main_vfx_guid)._revision > vfx_asset_revision_before_controls &&
                    resources.GetHandle<VfxAsset>(main_vfx_guid).GetRevision() > vfx_snapshot_revision_before_controls,
                "runtime controls leave component values untouched while explicit VFX reload advances asset tokens");
        require_scene_revisions("StopDrain, Restart, StopClear, and Restart controls", scene_revision_after_budget_authoring,
                                scene_asset_revision_after_budget_authoring);
        Require(scene_manager.SaveScene(*scene), "saving a Scene during playback persists component settings, not runtime particles");

        const ECS::Entity component_only_entity = scene->AddObject("ComponentRemoval");
        scene->GetRegister().AddComponent<ECS::VfxComponent>(component_only_entity)._asset_guid = main_vfx_guid;
        Require(vfx_system->Control(scene->GetRegister(), component_only_entity, ECS::EVfxPlaybackAction::kPlay, error),
                "an independent entity can own a separate CPU instance");
        Advance(scene_manager, 1u);
        const u32 reserved_before_component_remove = vfx_system->ReservedParticleCount();
        scene->GetRegister().RemoveComponent<ECS::VfxComponent>(component_only_entity);
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        error.clear();
        Require(!vfx_system->Inspect(scene->GetRegister(), component_only_entity, main_runtime, error) && error == "vfx_component_missing" &&
                    vfx_system->ReservedParticleCount() < reserved_before_component_remove,
                "component removal reconciles and releases only its owning runtime instance");
        const Ref<const ECS::VfxRenderSnapshotList> after_component_remove = vfx_system->RenderSnapshots();
        Require(after_component_remove != nullptr && !HasParticleEntity(*after_component_remove, component_only_entity),
                "removed VfxComponent no longer publishes its particle packet");

        const ECS::Entity deleted_entity = scene->AddObject("GenerationReuse");
        const Guid deleted_entity_guid = scene->GetEntityGuid(deleted_entity);
        scene->GetRegister().AddComponent<ECS::VfxComponent>(deleted_entity)._asset_guid = main_vfx_guid;
        Require(vfx_system->Control(scene->GetRegister(), deleted_entity, ECS::EVfxPlaybackAction::kPlay, error),
                "an entity with a new full handle owns an independent VFX runtime state");
        Advance(scene_manager, 1u);
        const Ref<const ECS::VfxRenderSnapshotList> render_borrow_before_delete = vfx_system->RenderSnapshots();
        Require(render_borrow_before_delete != nullptr && HasParticleEntity(*render_borrow_before_delete, deleted_entity),
                "the pending-delete entity has an independently owned immutable render packet");
        scene->RemoveObject(deleted_entity);
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        Require(!scene->IsValidEntity(deleted_entity) && scene->FindEntity(deleted_entity_guid) == ECS::kInvalidEntity,
                "Scene defers entity deletion to its owner update boundary");
        scene_manager.LateUpdate(1.0f / 60.0f, 0.0f);
        error.clear();
        const Ref<const ECS::VfxRenderSnapshotList> after_delete = vfx_system->RenderSnapshots();
        Require(!vfx_system->Inspect(scene->GetRegister(), deleted_entity, main_runtime, error) && error == "stale_entity" &&
                    after_delete != nullptr && !HasParticleEntity(*after_delete, deleted_entity) &&
                    HasParticleEntity(*render_borrow_before_delete, deleted_entity),
                "stale full Entity cleanup drops current runtime ownership while the prior packet remains valid");
        ECS::Entity recycled_entity = ECS::kInvalidEntity;
        for (u32 attempt = 0u; attempt < ECS::kMaxEntityCapacity && recycled_entity == ECS::kInvalidEntity; ++attempt)
        {
            const ECS::Entity candidate = scene->AddObject("GenerationReuseCandidate");
            if (ECS::EntityIndex(candidate) == ECS::EntityIndex(deleted_entity)) recycled_entity = candidate;
        }
        Require(recycled_entity != ECS::kInvalidEntity, "Entity allocator eventually reuses the deleted slot after earlier free indices");
        Require(ECS::EntityIndex(recycled_entity) == ECS::EntityIndex(deleted_entity) &&
                    ECS::EntityGeneration(recycled_entity) != ECS::EntityGeneration(deleted_entity),
                "reused entity slot receives a fresh generation");
        error.clear();
        Require(!vfx_system->Inspect(scene->GetRegister(), deleted_entity, main_runtime, error) && error == "stale_entity",
                "the predecessor's full Entity identity remains rejected after its slot is reused");
        scene->GetRegister().AddComponent<ECS::VfxComponent>(recycled_entity)._asset_guid = main_vfx_guid;
        const ECS::VfxRuntimeSnapshot recycled_runtime = Inspect(*vfx_system, *scene, recycled_entity);
        Require(!recycled_runtime._available && recycled_runtime._state == EVfxInstanceState::kStopped,
                "a replacement entity cannot inherit its predecessor's particles or playback state");

        Require(scene->EditRevision() > explicit_play_revision,
                "authored enable edits and entity/component structure changes advance the Scene edit revision");
        const Ref<const VfxEffectDesc> retired_description = MakeRef<VfxEffectDesc>(retired_asset_snapshot->GetDescription());
        Require(retired_description != nullptr && !retired_description->_emitters.empty(),
                "a prior immutable VFX description remains usable after publication and reload");
        std::ofstream report(root / "VfxSceneSmoke-report.txt", std::ios::binary | std::ios::trunc);
        report << "scene_asset_guid " << scene_guid.ToString() << '\n'
               << "vfx_asset_guid " << main_vfx_guid.ToString() << '\n'
               << "entity_count " << scene->EntityNum() << '\n'
               << "scene_dependencies 3\ncpu_only true\n";
        Require(report.good(), "scene runtime smoke report is stored inside the isolated artifact root");
        if (scene_manager.IsPlaying()) scene_manager.ExitPlayMode();
        if (scene_manager.IsSimulating()) scene_manager.ExitSimulateMode();
        std::cout << "VfxSceneSmoke PASS\n";
    }
    catch (const std::exception &exception)
    {
        std::cerr << "VfxSceneSmoke FAIL: " << exception.what() << '\n';
        result = 1;
    }
    cleanup();
    return result;
}
