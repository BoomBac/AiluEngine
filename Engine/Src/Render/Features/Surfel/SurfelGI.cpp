#include "Framework/Common/JobSystem.h"
#include <optional>
#include "Render/RenderingData.h"
#include "Framework/Core/FnvHash.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "Render/Features/Surfel/SurfelGI.h"

#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Math/MatrixMath.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Render/Texture.h"
#include "Render/LightTransport/CpuTraceSceneAdapter.h"
#include "Scene/Components/GIComponents.h"
#include "Scene/Scene.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kMaxCascadeCount = 5u;
        std::atomic<u64> s_reference_export_serial{0u};

        const ShaderPropertyId kCameraDepthTexturePropertyId = Shader::PropertyID("_CameraDepthTexture");
        const ShaderPropertyId kCameraNormalsTexturePropertyId = Shader::PropertyID("_CameraNormalsTexture");
        const ShaderPropertyId kDebugCascadePropertyId = Shader::PropertyID("_DebugCascade");
        const ShaderPropertyId kDebugShowIrradiancePropertyId = Shader::PropertyID("_DebugShowIrradiance");
        const ShaderPropertyId kDebugOpaqueDisksPropertyId = Shader::PropertyID("_DebugOpaqueDisks");
        const ShaderPropertyId kDebugIrradianceExposurePropertyId = Shader::PropertyID("_DebugIrradianceExposure");
        const ShaderPropertyId kDebugLightingModePropertyId = Shader::PropertyID("_DebugLightingMode");
        const ShaderPropertyId kDebugFrameIndexPropertyId = Shader::PropertyID("_DebugFrameIndex");
    }// namespace

    struct SurfelGIFeature::ReferenceCompletionOwner
    {
        SurfelGIFeature *_feature = nullptr;
    };

    SurfelGIFeature::SurfelGIFeature()
        : RenderFeature("SurfelGI"), _prepare_pass(*this), _debug_pass(*this)
    {
        _reference_completion_owner = MakeRef<ReferenceCompletionOwner>();
        _reference_completion_owner->_feature = this;
        _debug_disk_shader = AssetSystem::Get().Load<Shader>("Shaders/hlsl/surfel_debug_disk.alasset");
        _coverage_debug_shader = AssetSystem::Get().Load<Shader>("Shaders/hlsl/surfel_coverage_debug.alasset");
        _tile_grid_shader = AssetSystem::Get().Load<Shader>("Shaders/hlsl/surfel_tile_grid.alasset");
        _debug_coverage_shader = AssetSystem::Get().Load<ComputeShader>(
            "Shaders/hlsl/Compute/surfel_debug_coverage.alasset");
        const auto debug_coverage_shader_snapshot = _debug_coverage_shader.Get();
        if (_debug_coverage_shader != nullptr)
            _debug_coverage_kernel = debug_coverage_shader_snapshot->FindKernel("SurfelDebugCoverageCS");

        const auto debug_disk_shader_snapshot = _debug_disk_shader.Get();
        if (_debug_disk_shader != nullptr)
            _debug_disk_material = MakeRef<Material>(debug_disk_shader_snapshot.get(), "Runtime/SurfelDebugDisk");
        const auto coverage_debug_shader_snapshot = _coverage_debug_shader.Get();
        if (_coverage_debug_shader != nullptr)
            _coverage_debug_material = MakeRef<Material>(coverage_debug_shader_snapshot.get(), "Runtime/SurfelCoverageDebug");
        const auto tile_grid_shader_snapshot = _tile_grid_shader.Get();
        if (_tile_grid_shader != nullptr)
            _tile_grid_material = MakeRef<Material>(tile_grid_shader_snapshot.get(), "Runtime/SurfelTileGrid");
    }

    SurfelGIFeature::~SurfelGIFeature()
    {
        _reference_stopping = true;
        if (_reference_completion_owner)
            _reference_completion_owner->_feature = nullptr;
        CancelReferenceFill();
    }

    bool SurfelGIFeature::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._purpose == ERenderPurpose::kCamera && !view_config._is_cubemap &&
               view_config._path == ERenderPath::kDeferred;
    }

    void SurfelGIFeature::LoadDefaultDebugFixture(const Vector3f &anchor)
    {
        ClearDebugFixture();
        const u32 current_frame = Application::Instance() != nullptr ? static_cast<u32>(Application::Get().GetFrameCount()) : 0u;
        _debug_source.LoadDefaultFixture(anchor, current_frame);
        _debug_stats._fixture_point_count = _debug_source.PointCount();
        _debug_stats._fixture_buffer_bytes = _debug_source.Capacity() * sizeof(SurfelDebugData);
    }

    void SurfelGIFeature::ClearDebugFixture()
    {
        CancelReferenceFill();
        _debug_source.Clear();
        _static_scene.reset();
        _static_surfels.clear();
        _gpu_surfels.clear();
        _surfel_buffer.reset();
        _surfel_buffer_capacity = 0u;
        _surfel_buffer_dirty = false;
        const u64 build_serial = _static_stats._build_serial;
        _static_stats = {};
        _static_stats._build_serial = build_serial;
        _reference_result = {};
        _reference_last_message = "Point set cleared";
        _reference_last_succeeded = false;
        _reference_scene_bound = false;
        _reference_stale = false;
        _reference_scene_edit_revision = 0u;
        _reference_scene.reset();
        _debug_stats._fixture_point_count = 0u;
        _debug_stats._fixture_buffer_bytes = 0u;
        _debug_stats._rendered_disk_count = 0u;
    }

    void SurfelGIFeature::SynchronizeStaticScene(const SceneManagement::Scene &scene)
    {
        const auto current = scene.LifetimeReference().lock();
        if (ReferencePending() && _pending_reference_scene_bound)
        {
            const auto pending_owner = _pending_reference_scene.lock();
            if (!pending_owner || pending_owner != current || pending_owner->_scene != &scene ||
                scene.EditRevision() != _pending_reference_scene_edit_revision)
                CancelReferenceFill();
        }
        const auto reference_owner = _reference_scene.lock();
        if (_reference_result._success && _reference_scene_bound &&
            (!reference_owner || reference_owner != current || reference_owner->_scene != &scene))
        {
            ResetReference();
            _reference_last_message = "Scene changed; previous scene-bound reference lighting reset";
        }
        else if (_reference_result._success && _reference_scene_bound &&
                 scene.EditRevision() != _reference_scene_edit_revision)
        {
            _reference_stale = true;
            _reference_last_succeeded = false;
            _reference_last_message = "Scene edit revision changed; published reference is stale; refill explicitly";
        }
        if (!_static_stats._has_result)
            return;
        const auto owner = _static_scene.lock();
        if (!owner || owner != current || owner->_scene != &scene)
        {
            ClearDebugFixture();
            _static_stats._message = "Scene changed; rebuild";
        }
    }

    bool SurfelGIFeature::RebuildStatic(const SceneManagement::Scene &scene)
    {
        using Clock = std::chrono::steady_clock;
        SynchronizeStaticScene(scene);
        const auto start = Clock::now();
        SurfelStaticBuildStats attempt;
        attempt._build_serial = _static_stats._build_serial + 1u;
        auto fail = [&](const String &message)
        {
            attempt._message = message;
            attempt._has_result = _static_stats._has_result;
            attempt._total_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            _static_stats = std::move(attempt);
            LOG_WARNING("CPU Surfel build failed: {} (previous snapshot retained: {})", message, _static_stats._has_result);
            return false;
        };
        try
        {
            const auto scene_reference = scene.LifetimeReference();
            if (!std::isfinite(_static_config._sample_spacing) || _static_config._sample_spacing < 1e-6f ||
                _static_config._max_candidate_count == 0u || _static_config._max_candidate_count > std::numeric_limits<u32>::max() ||
                _static_config._max_surfel_count == 0u || _static_config._max_surfel_count > std::numeric_limits<u32>::max())
                return fail("Invalid spacing or budget");

            auto geometry = ExtractStaticSurfelTriangles(scene);
            attempt._scene = geometry._stats;
            attempt._extraction_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            if (!geometry._success)
                return fail(geometry._error);
            if (geometry._triangles.empty())
                return fail("No opaque static geometry");

            SurfelCandidateConfig candidate_config;
            candidate_config._sample_spacing = _static_config._sample_spacing;
            candidate_config._max_candidate_count = _static_config._max_candidate_count;
            const auto candidate_start = Clock::now();
            auto candidates = GenerateSurfelCandidates(geometry._triangles, candidate_config);
            attempt._candidates = candidates._stats;
            attempt._candidate_ms = std::chrono::duration<double, std::milli>(Clock::now() - candidate_start).count();
            if (!candidates.Succeeded())
                return fail(SurfelCandidateBuildErrorToString(candidates._error));

            auto placement_config = _static_config;
            placement_config._max_surfel_count = std::min(placement_config._max_surfel_count, size_t(SurfelDebugSource::kMaxDebugSurfels));
            auto placement = PlaceStaticSurfels(candidates._candidates, placement_config);
            attempt._placement = std::move(placement._stats);
            if (!placement.Succeeded())
                return fail(SurfelPlacementErrorToString(placement._error));

            Vector<SurfelDebugData> points;
            points.reserve(placement._surfels.size());
            Vector<Surfel> gpu_surfels;
            gpu_surfels.reserve(placement._surfels.size());
            for (const auto &surfel : placement._surfels)
            {
                SurfelDebugData point{};
                point._position = surfel._position;
                point._normal = surfel._normal;
                point._radius = _static_debug_disk_radius; // Debug support only; never controls placement spacing.
                points.push_back(point); // Zeroed lighting history belongs to this new stable index.
                Surfel gpu_surfel{};
                gpu_surfel._position = surfel._position;
                gpu_surfel._spacing = placement_config._sample_spacing;
                gpu_surfel._normal = surfel._normal;
                gpu_surfel._surface_id = surfel._surface_id;
                gpu_surfel._irradiance = Vector3f::kZero;
                gpu_surfel._sample_count = 0u;
                gpu_surfels.push_back(gpu_surfel);
            }
            attempt._message = "Ready (static snapshot)";
            attempt._has_result = true;
            attempt._last_build_succeeded = true;
            attempt._total_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            // All CPU validation/allocation precedes replacement. SetPoints cannot clamp this capacity-checked result.
            if (!_debug_source.TrySetPoints(points))
                return fail("Unable to atomically publish the complete debug point set");
            _static_surfels = std::move(placement._surfels);
            _gpu_surfels = std::move(gpu_surfels);
            _reference_result = {};
            _reference_last_message = "Placement changed; reference lighting reset";
            _reference_last_succeeded = false;
            _reference_scene_bound = false;
            _reference_stale = false;
            _reference_scene_edit_revision = 0u;
            _reference_scene.reset();
            _surfel_buffer_dirty = true;
            _static_scene = scene_reference;
            _static_stats = std::move(attempt);
            _debug_stats._fixture_point_count = _debug_source.PointCount();
            LOG_INFO("CPU Surfel build: {} triangles, {} candidates, {} surfels, {} ms", _static_stats._scene._source_triangles,
                     _static_stats._candidates._candidate_count, _debug_source.PointCount(), _static_stats._total_ms);
            return true;
        }
        catch (const std::bad_alloc &)
        {
            return fail("CPU allocation failed");
        }
        catch (const std::exception &error)
        {
            LOG_WARNING("CPU Surfel exception: {}", error.what());
            return fail("CPU build exception");
        }
    }

    bool SurfelGIFeature::SetStaticDebugDiskRadius(f32 radius)
    {
        if (!std::isfinite(radius) || radius <= 0.0f)
            return false;
        _static_debug_disk_radius = radius;
        if (_static_stats._has_result)
        {
            _debug_source.SetDiskRadius(radius);
            ResetReference();
        }
        return true;
    }

    bool SurfelGIFeature::FillReference(const SceneManagement::Scene *scene, String &error,
                                       ReferenceCompletionCallback completion, ReferenceProgressCallback progress)
    try
    {
        using Clock = std::chrono::steady_clock;
        const auto operation_start = Clock::now();
        if (_reference_stopping || ReferencePending())
        {
            error = _reference_stopping ? "Surfel reference owner is shutting down" : "A Surfel reference fill request is already pending";
            return false;
        }
        if (auto *app = Application::Instance(); app != nullptr && !Application::IsMainThread())
        {
            error = "Surfel reference submission requires the owner/main thread";
            return false;
        }
        auto fail = [this, &error](const String &message)
        {
            error = message;
            _reference_last_message = message;
            _reference_last_succeeded = false;
            return false;
        };
        if (_reference_result._success &&
            _reference_result._point_revision != _debug_source.PointRevision())
        {
            _reference_result = {};
            _reference_last_message = "Point revision changed; previous reference result invalidated";
            _reference_last_succeeded = false;
            _reference_scene_bound = false;
            _reference_stale = false;
            _reference_scene_edit_revision = 0u;
            _reference_scene.reset();
        }
        if (_debug_source.PointCount() == 0u)
            return fail("Reference fill requires a non-empty Surfel point set");
        if (scene != nullptr)
        {
            SynchronizeStaticScene(*scene);
            if (_debug_source.PointCount() == 0u)
                return fail("Scene synchronization cleared the stale Surfel point set; rebuild placement first");
        }
        if (_debug_source.PointCount() > SurfelDebugSource::kMaxDebugSurfels ||
            _debug_source.PointCount() > LightTransport::kMaxSurfelReferencePoints)
            return fail("Reference fill rejects Surfel point sets above the fixed 4096 point capacity");
        if (_gpu_surfels.size() != 0u && _gpu_surfels.size() != _debug_source.PointCount())
            return fail("Runtime Surfel and debug point counts differ; rebuild or clear the point set");

        const auto point_revision = _debug_source.PointRevision();
        LightTransport::CpuTraceSceneSnapshot snapshot;
        const LightTransport::CpuTraceScene *trace_scene = nullptr;
        u64 scene_revision = 0u;
        if (_reference_config._mode == LightTransport::ESurfelReferenceMode::kCpuReference)
        {
            if (scene == nullptr)
                return fail("CPU reference fill requires a live Scene");
            snapshot = LightTransport::BuildCpuTraceSceneSnapshot(*scene);
            if (!snapshot._success)
                return fail(snapshot._error.empty() ? String("CPU trace scene snapshot failed") : snapshot._error);
            trace_scene = &snapshot._scene;
            scene_revision = snapshot._scene.SnapshotRevision();
        }

        Vector<LightTransport::SurfelReferencePoint> input_points;
        input_points.reserve(_debug_source.PointCount());
        for (u32 point_index = 0u; point_index < _debug_source.PointCount(); ++point_index)
        {
            const auto &source = _debug_source.Points()[point_index];
            LightTransport::SurfelReferencePoint point;
            point._stable_id = point_index;
            point._position = source._position;
            point._normal = source._normal;
            input_points.push_back(point);
        }

        const auto settings = _reference_config;
        if (!LightTransport::ValidateSurfelReferenceRequest(input_points, trace_scene, scene_revision, settings, error))
            return fail(error);
        std::shared_ptr<const LightTransport::CpuTraceScene> owned_scene;
        if (trace_scene != nullptr)
            owned_scene = MakeRef<LightTransport::CpuTraceScene>(std::move(snapshot._scene));
        const u64 request_id = ++_reference_request_id;
        const std::weak_ptr<ReferenceCompletionOwner> owner = _reference_completion_owner;
        auto ready = [owner, request_id]()
        {
            if (auto *app = Application::Instance())
                app->_dispatcher.Enqueue([owner, request_id]()
                {
                    if (const auto target = owner.lock(); target && target->_feature != nullptr &&
                        target->_feature->ReferenceRequestId() == request_id)
                        target->_feature->PollReferenceFill();
                });
        };
        _reference_prepare_ms = std::chrono::duration<double, std::milli>(Clock::now() - operation_start).count();
        _reference_job = LightTransport::SubmitSurfelReferenceFill(JobSystem::Get(), std::move(input_points), std::move(owned_scene),
            scene_revision, point_revision, settings, std::move(ready), std::move(progress));
        if (!_reference_job.IsValid())
            return fail("Surfel reference request could not be scheduled");
        _pending_reference_scene = scene != nullptr ? scene->LifetimeReference() : std::weak_ptr<SceneManagement::SceneLifetimeReference>{};
        _pending_reference_scene_bound = scene != nullptr;
        _pending_reference_scene_edit_revision = scene != nullptr ? scene->EditRevision() : 0u;
        _pending_reference_point_revision = point_revision;
        _reference_completion = std::move(completion);
        _reference_completed_samples = 0u;
        _reference_total_samples = _reference_job.TotalSamples();
        _reference_last_message = "Reference fill running";
        _reference_last_succeeded = false;
        error.clear();
        return true;
    }
    catch (const std::exception &exception)
    {
        error = String("Surfel reference request failed: ") + exception.what();
        _reference_last_message = error;
        _reference_last_succeeded = false;
        return false;
    }

    u64 SurfelGIFeature::ReferenceCompletedSamples() const
    {
        return ReferencePending() ? _reference_job.CompletedSamples() : _reference_completed_samples;
    }

    u64 SurfelGIFeature::ReferenceTotalSamples() const
    {
        return ReferencePending() ? _reference_job.TotalSamples() : _reference_total_samples;
    }

    void SurfelGIFeature::NotifyReferenceCompletion(u64 request_id, bool success, const String &message)
    {
        auto notification = std::move(_reference_completion);
        _reference_completion = {};
        if (success)
        {
            LOG_INFO("Surfel reference request {} completed: {}", request_id, message);
        }
        else
        {
            LOG_WARNING("Surfel reference request {} finished: {}", request_id, message);
        }
        if (notification)
        {
            try { notification(request_id, success, message); }
            catch (const std::exception &exception) { LOG_WARNING("Surfel reference completion callback failed: {}", exception.what()); }
            catch (...) { LOG_WARNING("Surfel reference completion callback failed"); }
        }
    }

    void SurfelGIFeature::CancelReferenceFill()
    {
        if (!ReferencePending())
            return;
        const u64 request_id = _reference_request_id;
        _reference_completed_samples = _reference_job.CompletedSamples();
        _reference_total_samples = _reference_job.TotalSamples();
        _reference_job.Cancel();
        _reference_job = {};
        _pending_reference_scene.reset();
        _pending_reference_scene_bound = false;
        _reference_last_message = "Reference fill cancelled";
        _reference_last_succeeded = false;
        NotifyReferenceCompletion(request_id, false, _reference_last_message);
    }

    void SurfelGIFeature::PollReferenceFill()
    {
        if (!ReferencePending() || _reference_stopping)
            return;
        if (Application::Instance() != nullptr && !Application::IsMainThread())
            return;
        const auto source = _pending_reference_scene.lock();
        const SceneManagement::Scene *scene = source != nullptr ? source->_scene : nullptr;
        if ((_pending_reference_scene_bound &&
             (scene == nullptr || scene->EditRevision() != _pending_reference_scene_edit_revision)) ||
            _pending_reference_point_revision != _debug_source.PointRevision())
        {
            CancelReferenceFill();
            _reference_last_message = "Reference fill cancelled because its scene or point revision changed";
            return;
        }
        if (!_reference_job.IsReady())
            return;
        std::optional<GraphicsContext::ScopedSubmissionPause> submission_pause;
        if (g_pGfxContext != nullptr)
            submission_pause.emplace(*g_pGfxContext);
        if (auto *app = Application::Instance())
            app->WaitForPendingRenderFrame();
        LightTransport::SurfelReferenceFillResult candidate;
        if (!_reference_job.TryTakeResult(candidate))
            return;
        const u64 request_id = _reference_request_id;
        _reference_completed_samples = _reference_job.CompletedSamples();
        _reference_total_samples = _reference_job.TotalSamples();
        _reference_job = {};
        _pending_reference_scene.reset();
        _pending_reference_scene_bound = false;
        String error;
        bool success = candidate._success;
        if (success)
        {
            try { success = PublishReferenceResult(std::move(candidate), scene, error); }
            catch (const std::exception &exception) { success = false; error = exception.what(); }
            catch (...) { success = false; error = "Unknown reference publication error"; }
        }
        else
            error = candidate._error.empty() ? String("Surfel reference worker failed") : candidate._error;
        if (!success)
        {
            _reference_last_succeeded = false;
            _reference_last_message = error;
        }
        NotifyReferenceCompletion(request_id, success, _reference_last_message);
    }

    bool SurfelGIFeature::PublishReferenceResult(LightTransport::SurfelReferenceFillResult candidate,
                                                   const SceneManagement::Scene *scene, String &error)
    {
        const u64 point_revision = candidate._point_revision;
        auto fail = [&error](const String &message) { error = message; return false; };
        if (candidate._points.size() != _debug_source.PointCount() || point_revision != _debug_source.PointRevision())
            return fail("Surfel point revision or count changed before reference publication");

        Vector<SurfelDebugData> debug_candidate = _debug_source.Points();
        const u32 update_frame = Application::Instance() != nullptr ? static_cast<u32>(Application::Get().GetFrameCount()) : 0u;
        for (size_t point_index = 0u; point_index < candidate._points.size(); ++point_index)
        {
            const auto &filled = candidate._points[point_index];
            if (filled._stable_id != point_index)
                return fail("Reference result stable IDs do not match the fixed point ordering");
            debug_candidate[point_index]._irradiance = filled._irradiance;
            debug_candidate[point_index]._sample_count = filled._sample_count;
            debug_candidate[point_index]._last_update_frame = update_frame;
            if (!_gpu_surfels.empty())
            {
                const auto &source = _debug_source.Points()[point_index];
                const auto &runtime = _gpu_surfels[point_index];
                if (runtime._position != source._position || runtime._normal != source._normal)
                    return fail("Runtime Surfel geometry identity differs from the debug point set");
                if (!_static_surfels.empty() &&
                    (runtime._surface_id != _static_surfels[point_index]._surface_id ||
                     runtime._spacing != _static_config._sample_spacing))
                    return fail("Runtime Surfel stable ID or placement spacing changed");
            }
        }
        if (!_debug_source.TryApplyLighting(point_revision, debug_candidate))
            return fail("Surfel point revision or geometry identity changed before lighting publication");
        for (size_t point_index = 0u; point_index < candidate._points.size() && !_gpu_surfels.empty(); ++point_index)
        {
            _gpu_surfels[point_index]._irradiance = candidate._points[point_index]._irradiance;
            _gpu_surfels[point_index]._sample_count = candidate._points[point_index]._sample_count;
        }
        _surfel_buffer_dirty = !_gpu_surfels.empty();

        _reference_result = std::move(candidate);
        _reference_result._elapsed_milliseconds += _reference_prepare_ms;
        _reference_last_message = "Reference fill completed";
        _reference_last_succeeded = true;
        _reference_stale = false;
        if (scene != nullptr)
        {
            _reference_scene = scene->LifetimeReference();
            _reference_scene_bound = true;
            _reference_scene_edit_revision = scene->EditRevision();
        }
        else
        {
            _reference_scene.reset();
            _reference_scene_bound = false;
            _reference_scene_edit_revision = 0u;
        }
        error.clear();
        return true;
    }

    void SurfelGIFeature::ResetReference()
    {
        CancelReferenceFill();
        Vector<SurfelDebugData> debug_candidate = _debug_source.Points();
        const u32 update_frame = Application::Instance() != nullptr ? static_cast<u32>(Application::Get().GetFrameCount()) : 0u;
        for (auto &point : debug_candidate)
        {
            point._irradiance = Vector3f::kZero;
            point._sample_count = 0u;
            point._last_update_frame = update_frame;
        }
        if (!_debug_source.TryApplyLighting(_debug_source.PointRevision(), debug_candidate))
        {
            _reference_last_message = "Reset failed because the Surfel point set changed";
            _reference_last_succeeded = false;
            return;
        }
        for (auto &surfel : _gpu_surfels)
        {
            surfel._irradiance = Vector3f::kZero;
            surfel._sample_count = 0u;
        }
        _surfel_buffer_dirty = !_gpu_surfels.empty();
        _reference_result = {};
        _reference_last_message = "Reference lighting reset";
        _reference_last_succeeded = true;
        _reference_scene_bound = false;
        _reference_stale = false;
        _reference_scene_edit_revision = 0u;
        _reference_scene.reset();
    }

    bool SurfelGIFeature::ExportReference(const String &path, String &error) const
    {
        if (!_reference_result._success)
        {
            error = "No completed Surfel reference result is available";
            return false;
        }
        if (_reference_result._settings._mode != _reference_config._mode)
        {
            error = "Cannot export a result after the active reference mode changed";
            return false;
        }
        if (_reference_result._point_revision != _debug_source.PointRevision())
        {
            error = "Cannot export a reference result after its Surfel point revision changed";
            return false;
        }
        if (_reference_stale)
        {
            error = "Cannot export a stale Surfel reference result; refill after the scene edit";
            return false;
        }
        const auto reference_owner = _reference_scene.lock();
        if (_reference_scene_bound && (!reference_owner || reference_owner->_scene == nullptr))
        {
            error = "Cannot export a scene-bound reference result after its source Scene was destroyed";
            return false;
        }
        if (_reference_scene_bound && reference_owner->_scene->EditRevision() != _reference_scene_edit_revision)
        {
            error = "Cannot export a stale scene-bound reference result; refill after the scene edit";
            return false;
        }
        std::filesystem::path temporary_path;
        try
        {
            const std::filesystem::path output_path = std::filesystem::u8path(path);
            String extension = output_path.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
            if (extension != ".csv" && extension != ".json")
            {
                error = "Surfel reference export supports only .csv and .json";
                return false;
            }
            const auto serial = s_reference_export_serial.fetch_add(1u, std::memory_order_relaxed);
            const std::wstring temporary_suffix = L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
                                                  std::to_wstring(serial) + L"." +
                                                  std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count());
            temporary_path = std::filesystem::path(output_path.wstring() + temporary_suffix);
            bool succeeded = false;
            {
                std::ofstream output(temporary_path, std::ios::out | std::ios::trunc);
                if (!output)
                {
                    std::error_code ignored;
                    std::filesystem::remove(temporary_path, ignored);
                    error = "Unable to open Surfel reference temporary export path";
                    return false;
                }
                succeeded = extension == ".csv"
                    ? LightTransport::WriteSurfelReferenceCsv(output, _reference_result, error)
                    : LightTransport::WriteSurfelReferenceJson(output, _reference_result, error);
                output.flush();
                succeeded = succeeded && output.good();
                output.close();
                succeeded = succeeded && !output.fail();
            }
            if (!succeeded)
            {
                std::error_code ignored;
                std::filesystem::remove(temporary_path, ignored);
                if (error.empty())
                    error = "Failed while writing Surfel reference temporary export";
                return false;
            }
            if (MoveFileExW(temporary_path.c_str(), output_path.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0)
            {
                std::error_code ignored;
                std::filesystem::remove(temporary_path, ignored);
                error = "Unable to atomically replace Surfel reference export";
                return false;
            }
            error.clear();
            return true;
        }
        catch (const std::exception &exception)
        {
            if (!temporary_path.empty())
            {
                std::error_code ignored;
                std::filesystem::remove(temporary_path, ignored);
            }
            error = String("Surfel reference export failed: ") + exception.what();
            return false;
        }
    }

    u64 SurfelGIFeature::StaticGeometryChecksum() const
    {
        if (!_static_stats._has_result)
            return 0u;
        u64 hash = ::Ailu::Hash::kFnv1a64OffsetBasis;
        auto append = [&hash](u32 value)
        {
            for (u32 byte = 0u; byte < 4u; ++byte)
            {
                hash = ::Ailu::Hash::Fnv1a64Byte(hash, static_cast<u8>(value >> (byte * 8u)));
            }
        };
        append(_debug_source.PointCount());
        u32 index = 0u;
        for (const auto &point : _debug_source.Points())
        {
            append(index++);
            for (const f32 value : {point._position.x, point._position.y, point._position.z, point._normal.x, point._normal.y, point._normal.z})
                append(std::bit_cast<u32>(value));
        }
        for (const auto &surfel : _static_surfels)
        {
            append(surfel._surface_id);
            append(surfel._source_triangle);
        }
        return hash;
    }

    u64 SurfelGIFeature::ReferenceLightingHash() const
    {
        if (!_reference_result._success)
            return 0u;
        u64 hash = ::Ailu::Hash::kFnv1a64OffsetBasis;
        auto append = [&hash](u32 value)
        {
            for (u32 byte = 0u; byte < 4u; ++byte)
            {
                hash = ::Ailu::Hash::Fnv1a64Byte(hash, static_cast<u8>(value >> (byte * 8u)));
            }
        };
        for (const auto &point : _reference_result._points)
        {
            append(point._stable_id);
            append(std::bit_cast<u32>(point._irradiance.x));
            append(std::bit_cast<u32>(point._irradiance.y));
            append(std::bit_cast<u32>(point._irradiance.z));
            append(point._sample_count);
        }
        return hash;
    }

    void SurfelGIFeature::SyncSceneSettings(const SceneManagement::Scene &scene)
    {
        _has_active_component = false;
        const auto &registry = scene.GetRegister();
        u32 component_index = 0u;
        for (const auto &component : registry.View<ECS::SurfelGIComponent>())
        {
            const ECS::Entity entity = registry.GetEntity<ECS::SurfelGIComponent>(component_index++);
            component._spawn_once_requested = false;
            if (!scene.IsEntityEnabled(entity) || !registry.IsComponentEnabled<ECS::SurfelGIComponent>(entity) ||
                !component._enabled)
            {
                continue;
            }

            _settings._enabled = component._enabled;
            _settings._debug_draw_surfels = component._debug_draw_surfels;
            _settings._debug_coverage = component._debug_coverage;
            _settings._debug_draw_tile_grid = component._debug_draw_tile_grid;
            _settings._debug_show_irradiance = component._debug_show_irradiance;
            _settings._debug_lighting_mode = std::min(component._debug_lighting_mode, 3u);
            _settings._debug_opaque_disks = component._debug_opaque_disks;
            _settings._debug_irradiance_exposure = std::isfinite(component._debug_irradiance_exposure)
                ? std::max(component._debug_irradiance_exposure, 0.0f)
                : 1.0f;
            _settings._debug_cascade =
                std::clamp(component._debug_cascade, -1, static_cast<i32>(kMaxCascadeCount - 1u));
            _has_active_component = true;
            return;
        }
    }

    void SurfelGIFeature::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                          const ResolvedRenderViewConfig &view_config)
    {
        _debug_stats._fixture_point_count = _debug_source.PointCount();
        _debug_stats._fixture_buffer_bytes = _debug_source.Capacity() * sizeof(SurfelDebugData);
        _debug_stats._rendered_disk_count = 0u;
        _debug_stats._coverage_active = false;
        _debug_stats._tile_grid_active = false;

        if (view_config._purpose != ERenderPurpose::kCamera || view_config._is_cubemap)
            return;
        if (!IsActive() || rendering_data._scene_data._scene == nullptr || rendering_data._view._camera == nullptr)
            return;

        SynchronizeStaticScene(*rendering_data._scene_data._scene);
        SyncSceneSettings(*rendering_data._scene_data._scene);
        if (!_has_active_component)
            return;

        renderer.EnqueuePass(&_prepare_pass);
        if (_settings._debug_draw_surfels || _settings._debug_coverage || _settings._debug_draw_tile_grid)
            renderer.EnqueuePass(&_debug_pass);
    }

    bool SurfelGIFeature::UploadSurfelsIfDirty()
    {
        if (_gpu_surfels.empty())
            return false;
        const u32 count = static_cast<u32>(_gpu_surfels.size());
        if (_surfel_buffer == nullptr || _surfel_buffer_capacity < count)
        {
            BufferDesc desc;
            desc._target = EGPUBufferTarget::kStructured;
            desc._element_size = sizeof(Surfel);
            desc._element_num = count;
            desc._size = count * desc._element_size;
            desc._is_readable = false;
            desc._is_random_write = true;
            desc._is_create_srv = true;
            desc._is_create_uav = true; // Future lighting writers must declare their UAV access in RenderGraph.
            auto buffer = GPUBuffer::Create(desc, "SurfelGI_Surfels");
            if (buffer == nullptr)
                return false;
            _surfel_buffer = std::move(buffer);
            _surfel_buffer_capacity = count;
            _surfel_buffer_dirty = true;
        }
        if (_surfel_buffer_dirty)
        {
            Vector<Surfel> upload(_surfel_buffer_capacity);
            std::copy(_gpu_surfels.begin(), _gpu_surfels.end(), upload.begin());
            _surfel_buffer->SetPersistentData(reinterpret_cast<const u8 *>(upload.data()), static_cast<u32>(upload.size() * sizeof(Surfel)));
            _surfel_buffer_dirty = false;
        }
        return _surfel_buffer->IsReady();
    }

    void SurfelGIFeature::PrepareDeferredLighting(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        auto &lighting = rendering_data._rg_handles._surfel_lighting;
        lighting = {};
        if (!_static_stats._has_result || !UploadSurfelsIfDirty())
            return;
        lighting._buffer = _surfel_buffer;
        lighting._buffer_handle = graph.Import(_surfel_buffer.get());
        lighting._surfel_count = static_cast<u32>(_gpu_surfels.size());
    }

    SurfelPreparePass::SurfelPreparePass(SurfelGIFeature &feature)
        : RenderPass("Surfel Prepare"), _feature(&feature)
    {
        _event = ERenderPassEvent::kBeforeDeferedLighting;
    }

    void SurfelPreparePass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        _feature->PrepareDeferredLighting(graph, rendering_data);
    }

    SurfelDebugPass::SurfelDebugPass(SurfelGIFeature &feature)
        : RenderPass("Surfel Debug"), _feature(&feature)
    {
        _event = ERenderPassEvent::kAfterRender;
    }

    void SurfelDebugPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        if (_feature == nullptr || rendering_data._view._camera == nullptr)
            return;

        const u32 point_count = _feature->_debug_source.PointCount();
        const bool points_ready = point_count > 0u && _feature->_debug_source.UploadIfDirty();
        const bool draw_surfels = _feature->_settings._debug_draw_surfels && points_ready &&
                                  _feature->_debug_disk_material != nullptr &&
                                  rendering_data.FinalDepthHandle().IsValid();
        const bool draw_tile_grid = _feature->_settings._debug_draw_tile_grid &&
                                    _feature->_tile_grid_material != nullptr &&
                                    rendering_data._rg_handles._depth_tex.IsValid();

        const auto cov_cs = _feature->_debug_coverage_shader.Get();
        const auto cov_kernel = _feature->_debug_coverage_kernel;
        const bool cov_shader_ready = cov_cs != nullptr && cov_cs->IsKernelValid(cov_kernel) &&
            cov_cs->GetKernelVariantCompilationState(cov_kernel, cov_cs->ActiveVariant(cov_kernel)) ==
                EShaderVariantState::kReady;
        const bool draw_coverage = _feature->_settings._debug_coverage &&
                                   _feature->_coverage_debug_material != nullptr && cov_shader_ready &&
                                   rendering_data._rg_handles._depth_tex.IsValid() &&
                                   rendering_data._rg_handles._gbuffers[0].IsValid() &&
                                   (point_count == 0u ? _feature->_debug_source.EnsureDummyBufferReady() : points_ready);

        _feature->_debug_stats._fixture_point_count = point_count;
        _feature->_debug_stats._fixture_buffer_bytes =
            _feature->_debug_source.Capacity() * sizeof(SurfelDebugData);
        _feature->_debug_stats._rendered_disk_count = draw_surfels ? point_count : 0u;
        _feature->_debug_stats._coverage_active = draw_coverage;
        _feature->_debug_stats._tile_grid_active = draw_tile_grid;

        if (!draw_coverage && !draw_tile_grid && !draw_surfels)
            return;

        auto coverage_handle_ptr = std::make_shared<RDG::RGHandle>();
        if (draw_coverage)
        {
            TextureDesc coverage_desc(rendering_data._view._width, rendering_data._view._height, ERenderTargetFormat::kRFloat);
            coverage_desc._is_random_access = true;
            coverage_desc._mip_num = 1u;
            RDG::RGHandle cov_points_handle = graph.Import(_feature->_debug_source.CoverageBuffer());
            graph.AddPass("Surfel Debug Coverage", RDG::PassDesc(RDG::EPassType::kCompute),
                [&, coverage_handle_ptr, cov_points_handle, coverage_desc](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(rendering_data._rg_handles._depth_tex, EResourceUsage::kReadSRV);
                    builder.Read(rendering_data._rg_handles._gbuffers[0], EResourceUsage::kReadSRV);
                    builder.Read(cov_points_handle, EResourceUsage::kReadSRV);
                    *coverage_handle_ptr = builder.AllocTexture(coverage_desc, "SurfelGI_DebugCoverage");
                    *coverage_handle_ptr = builder.Write(*coverage_handle_ptr, EResourceUsage::kWriteUAV);
                },
                [this, coverage_handle_ptr, point_count](RDG::RenderGraph &graph, CommandBuffer *cmd,
                                                         const RenderPassContext &data)
                {
                    const auto shader = _feature->_debug_coverage_shader.Get();
                    const auto kernel = _feature->_debug_coverage_kernel;
                    shader->SetBuffer(kernel, "_DebugSurfelPool", _feature->_debug_source.CoverageBuffer());
                    shader->SetMatrix("_DebugCoverageInvVP", MatrixInverse(data._view._camera->GetViewProjJittered()));
                    shader->SetVector("_DebugCoverageSize", Vector4f(
                        static_cast<f32>(data._view._width), static_cast<f32>(data._view._height),
                        1.0f / static_cast<f32>(std::max(data._view._width, 1u)),
                        1.0f / static_cast<f32>(std::max(data._view._height, 1u))));
                    shader->SetInt("_DebugSurfelCount", static_cast<i32>(point_count));
                    shader->SetTexture(kernel, kCameraDepthTexturePropertyId,
                                       graph.Resolve<Texture>(data._rg_handles._depth_tex));
                    shader->SetTexture(kernel, kCameraNormalsTexturePropertyId,
                                       graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    shader->SetTexture(kernel, "_DebugCoverageTexture",
                                       graph.Resolve<Texture>(*coverage_handle_ptr));
                    const auto [gx, gy, gz] = shader->CalculateDispatchNum(kernel, data._view._width, data._view._height, 1u);
                    cmd->Dispatch(shader.get(), kernel, gx, gy, gz);
                });
        }

        const RDG::RGHandle coverage_handle = *coverage_handle_ptr;
        RDG::RGHandle color_target = rendering_data.FinalColorHandle();
        RDG::RGHandle depth_target = rendering_data.FinalDepthHandle();
        RDG::RGHandle tile_grid_source = rendering_data._rg_handles._depth_tex;
        RDG::RGHandle debug_points_handle;
        if (draw_surfels)
            debug_points_handle = graph.Import(_feature->_debug_source.Buffer());

        // Authored debug points are timestamped by logic ticks, including publication outside a render frame.
        const u32 debug_frame = Application::Instance() != nullptr ? static_cast<u32>(Application::Get().GetFrameCount()) : 0u;
        graph.AddPass("Surfel Debug Overlay", RDG::PassDesc(),
            [&, draw_coverage, draw_tile_grid, draw_surfels, coverage_handle](RDG::RenderGraphBuilder &builder)
            {
                if (draw_coverage)
                    builder.Read(coverage_handle, EResourceUsage::kReadSRV);
                if (draw_tile_grid)
                    builder.Read(tile_grid_source, EResourceUsage::kReadSRV);
                if (draw_surfels)
                {
                    builder.Read(debug_points_handle, EResourceUsage::kReadSRV);
                    builder.Read(depth_target, EResourceUsage::kDSV);
                }
                builder.Read(color_target, EResourceUsage::kWriteRTV);
                color_target = builder.Write(color_target, EResourceUsage::kWriteRTV);
                rendering_data.FinalColorHandle() = color_target;
                if (draw_surfels)
                {
                    depth_target = builder.Write(depth_target, EResourceUsage::kDSV);
                    rendering_data.FinalDepthHandle() = depth_target;
                }
            },
            [this, coverage_handle, tile_grid_source, draw_coverage, draw_tile_grid, draw_surfels, point_count, debug_frame]
            (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
            {
                if (draw_coverage && _feature->_coverage_debug_material != nullptr)
                {
                    cmd->SetRenderTargetLoadAction(data.FinalColorHandle(), ELoadStoreAction::kLoad);
                    cmd->Blit(coverage_handle, data.FinalColorHandle(), _feature->_coverage_debug_material.get());
                }

                if (draw_surfels)
                {
                    auto *mat = _feature->_debug_disk_material.get();
                    mat->SetBuffer("_DebugSurfelPool", _feature->_debug_source.Buffer());
                    mat->SetInt(kDebugCascadePropertyId, _feature->_settings._debug_cascade);
                    mat->SetInt(kDebugShowIrradiancePropertyId,
                                _feature->_settings._debug_show_irradiance ? 1 : 0);
                    mat->SetInt(kDebugOpaqueDisksPropertyId,
                                _feature->_settings._debug_opaque_disks ? 1 : 0);
                    mat->SetFloat(kDebugIrradianceExposurePropertyId,
                                  _feature->_settings._debug_irradiance_exposure);
                    mat->SetInt(kDebugLightingModePropertyId,
                                static_cast<i32>(_feature->_settings._debug_lighting_mode));
                    mat->SetInt(kDebugFrameIndexPropertyId,
                                static_cast<i32>(debug_frame));
                    cmd->SetRenderTargetLoadAction(data.FinalColorHandle(), ELoadStoreAction::kLoad);
                    cmd->SetRenderTargetLoadAction(data.FinalDepthHandle(), ELoadStoreAction::kLoad);
                    cmd->SetRenderTarget(data.FinalColorHandle(), data.FinalDepthHandle());
                    const auto color_request = graph.GetTextureCreateDesc(data.FinalColorHandle());
                    const auto &color_desc = color_request._key._resource;
                    cmd->SetViewport(Rect(0, 0, color_desc._extent._width, color_desc._extent._height));
                    cmd->SetScissorRect(Rect(0, 0, color_desc._extent._width, color_desc._extent._height));
                    cmd->DrawProcedural(mat, 0u, 48u, point_count);
                }

                if (draw_tile_grid)
                {
                    cmd->SetRenderTargetLoadAction(data.FinalColorHandle(), ELoadStoreAction::kLoad);
                    cmd->Blit(tile_grid_source, data.FinalColorHandle(), _feature->_tile_grid_material.get());
                }
            });
    }
}
