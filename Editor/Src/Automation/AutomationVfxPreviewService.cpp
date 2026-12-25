#include "Render/RenderingData.h"
#include "Automation/AutomationVfxPreviewService.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"

#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Project/ProjectManager.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/FrameResource.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"
#include "Render/Vfx/VfxRenderFeature.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxPreview.h"
#include "Vfx/VfxParameterAutomation.h"
#include "Vfx/VfxCompositionAutomation.h"
#include "Vfx/VfxGpuTelemetryAutomation.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <mutex>
#include <unordered_map>

namespace Ailu::Editor
{
    namespace
    {
        constexpr u32 kMaxPreviewSessions = 2u;
        constexpr u32 kMaxResolution = 512u;
        constexpr u32 kMaxCaptureSamples = 16u;
        constexpr u32 kMaxParticleSamples = 256u;
        constexpr u64 kReadLimitBytes = 8ull * 1024ull * 1024ull;
        constexpr u64 kCaptureTimeoutFrames = 600u;
        constexpr u32 kMaxRetainedCaptures = 8u;

        const char *SeekStateName(EVfxPreviewSeekState state)
        {
            switch (state)
            {
            case EVfxPreviewSeekState::kIdle:
                return "idle";
            case EVfxPreviewSeekState::kRunning:
                return "running";
            case EVfxPreviewSeekState::kCompleted:
                return "completed";
            case EVfxPreviewSeekState::kFailed:
                return "failed";
            case EVfxPreviewSeekState::kCancelled:
                return "cancelled";
            default:
                return "unknown";
            }
        }

        const char *PlaybackStateName(EVfxInstanceState state)
        {
            switch (state)
            {
            case EVfxInstanceState::kStopped:
                return "stopped";
            case EVfxInstanceState::kPlaying:
                return "playing";
            case EVfxInstanceState::kPaused:
                return "paused";
            case EVfxInstanceState::kDraining:
                return "draining";
            case EVfxInstanceState::kFinished:
                return "finished";
            default:
                return "unknown";
            }
        }

        const char *ImageCaptureStateName(Render::EImageCaptureState state)
        {
            switch (state)
            {
            case Render::EImageCaptureState::kPending:
                return "pending";
            case Render::EImageCaptureState::kCapturing:
                return "capturing";
            case Render::EImageCaptureState::kFinalizing:
                return "finalizing";
            case Render::EImageCaptureState::kCompleted:
                return "completed";
            case Render::EImageCaptureState::kCancelled:
                return "cancelled";
            case Render::EImageCaptureState::kFailed:
                return "failed";
            default:
                return "unknown";
            }
        }

        bool ReadFiniteVector(const AutomationObject &object, const char *name, Vector3f &value, String &error, f64 component_limit = 100000.0)
        {
            const auto found = object.find(name);
            if (found == object.end())
                return true;
            if (!found->second.IsArray() || found->second.AsArray().size() != 3u)
            {
                error = std::format("{} must contain three finite numbers", name);
                return false;
            }
            const auto &components = found->second.AsArray();
            for (const auto &component : components)
                if (!component.IsNumber() || !std::isfinite(component.AsFloat()) || std::abs(component.AsFloat()) > component_limit)
                {
                    error = std::format("{} components must be finite and within [-{},{}]", name, component_limit, component_limit);
                    return false;
                }
            value = {static_cast<f32>(components[0].AsFloat()), static_cast<f32>(components[1].AsFloat()), static_cast<f32>(components[2].AsFloat())};
            return true;
        }

        bool ReadResolution(const AutomationObject &arguments, u16 &width, u16 &height, String &error)
        {
            const auto found = arguments.find("resolution");
            if (found == arguments.end())
                return true;
            if (!found->second.IsArray() || found->second.AsArray().size() != 2u)
            {
                error = "resolution must be [width,height]";
                return false;
            }
            const auto &values = found->second.AsArray();
            for (const auto &value : values)
                if (!value.IsInt() || value.AsUInt() < 8u || value.AsUInt() > kMaxResolution)
                {
                    error = std::format("resolution dimensions must be integers in [8,{}]", kMaxResolution);
                    return false;
                }
            width = static_cast<u16>(values[0].AsUInt());
            height = static_cast<u16>(values[1].AsUInt());
            return true;
        }

        bool HasOnlyFields(const AutomationObject &arguments, std::initializer_list<StringView> allowed, String &error)
        {
            for (const auto &[key, value] : arguments)
            {
                (void)value;
                if (std::find(allowed.begin(), allowed.end(), StringView(key)) == allowed.end())
                {
                    error = "unknown field: " + key;
                    return false;
                }
            }
            return true;
        }

        bool ReadAssetGuid(const AutomationObject &arguments, Guid &guid, String &error)
        {
            const auto found = arguments.find("asset_guid");
            if (found == arguments.end() || !found->second.IsString())
            {
                error = "asset_guid is required";
                return false;
            }
            guid = Guid(found->second.AsString());
            if (!guid.IsValid() || guid.IsEmpty())
            {
                error = "asset_guid must be a valid nonempty GUID";
                return false;
            }
            return true;
        }

        bool ReadPng(const std::filesystem::path &path, u64 max_bytes, Vector<u8> &bytes, String &error)
        {
            std::error_code filesystem_error;
            const u64 file_size = std::filesystem::file_size(path, filesystem_error);
            if (filesystem_error)
            {
                error = "capture image is unavailable: " + filesystem_error.message();
                return false;
            }
            if (file_size > max_bytes)
            {
                error = "capture image exceeds the requested read limit";
                return false;
            }
            std::ifstream file(path, std::ios::binary);
            if (!file)
            {
                error = "failed to open capture image";
                return false;
            }
            bytes.resize(static_cast<size_t>(file_size));
            if (!bytes.empty() && !file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
            {
                error = "failed to read capture image";
                return false;
            }
            return true;
        }

        bool IsOwnedCaptureDirectory(const std::filesystem::path &project_root, const std::filesystem::path &capture_path, u64 capture_id)
        {
            if (project_root.empty() || project_root == project_root.root_path())
                return false;
            std::error_code filesystem_error;
            const std::filesystem::path expected_parent =
                std::filesystem::weakly_canonical(project_root / "Saved" / "Automation" / "VfxPreview", filesystem_error);
            if (filesystem_error)
                return false;
            const std::filesystem::path resolved_project = std::filesystem::weakly_canonical(project_root, filesystem_error);
            if (filesystem_error)
                return false;
            const std::filesystem::path parent_relative = expected_parent.lexically_relative(resolved_project);
            if (parent_relative.empty() || parent_relative.generic_string().starts_with(".."))
                return false;
            const std::filesystem::path resolved_capture = std::filesystem::weakly_canonical(capture_path, filesystem_error);
            if (filesystem_error)
                return false;
            return resolved_capture.parent_path() == expected_parent && resolved_capture.filename() == std::format("capture_{}", capture_id);
        }

        bool IsPathWithinCapture(const std::filesystem::path &project_root, const std::filesystem::path &capture_root, const std::filesystem::path &candidate,
                                 u64 capture_id)
        {
            if (!IsOwnedCaptureDirectory(project_root, capture_root, capture_id))
                return false;
            std::error_code filesystem_error;
            const std::filesystem::path resolved_capture = std::filesystem::weakly_canonical(capture_root, filesystem_error);
            if (filesystem_error)
                return false;
            const std::filesystem::path resolved_candidate = std::filesystem::weakly_canonical(candidate, filesystem_error);
            if (filesystem_error)
                return false;
            const std::filesystem::path relative = resolved_candidate.lexically_relative(resolved_capture);
            return !relative.empty() && !relative.is_absolute() && !relative.generic_string().starts_with("..");
        }

        AutomationValue Vector3Value(const Vector3f &value)
        {
            return AutomationValue(AutomationArray{AutomationValue(value.x), AutomationValue(value.y), AutomationValue(value.z)});
        }

        AutomationValue Vector2Value(const Vector2f &value)
        {
            return AutomationValue(AutomationArray{AutomationValue(value.x), AutomationValue(value.y)});
        }

        AutomationValue Vector4Value(const Vector4f &value)
        {
            return AutomationValue(AutomationArray{AutomationValue(value.x), AutomationValue(value.y), AutomationValue(value.z), AutomationValue(value.w)});
        }

        AutomationArray EmitterIdValues(const Vector<Guid> &emitter_ids)
        {
            AutomationArray values;
            for (const Guid &emitter_id : emitter_ids)
                values.emplace_back(AutomationValue(emitter_id.ToString()));
            return values;
        }

        struct VfxPreviewRenderDiagnosticSnapshot
        {
            std::mutex _mutex;
            Render::VfxRenderDiagnostics _diagnostics;
            bool _available = false;
        };

        AutomationValue RenderDiagnosticsValue(const Render::VfxRenderDiagnostics &diagnostics, bool available, u64 tick)
        {
            const auto value = [available](auto item) -> AutomationValue { return available ? AutomationValue(item) : AutomationValue(nullptr); };
            return AutomationValue(AutomationObject{{"available", AutomationValue(available)},
                                                    {"source", AutomationValue("VfxRenderFeature")},
                                                    {"sample_tick", value(tick)},
                                                    {"view_id", value(diagnostics._view_id)},
                                                    {"draw_count", value(diagnostics._draws)},
                                                    {"particles", value(diagnostics._particles)},
                                                    {"particles_count_scope", AutomationValue("cpu_packets_only")},
                                                    {"gpu_counts_available", AutomationValue(false)},
                                                    {"upload_bytes", value(diagnostics._upload_bytes)},
                                                    {"trail_points", value(diagnostics._trail_points)},
                                                    {"trail_vertices", value(diagnostics._trail_vertices)},
                                                    {"trail_indices", value(diagnostics._trail_indices)},
                                                    {"budget_dropped_trail_points", value(diagnostics._budget_dropped_trail_points)},
                                                    {"invalid_trail_points", value(diagnostics._invalid_trail_points)},
                                                    {"degenerate_trail_segments", value(diagnostics._degenerate_trail_segments)},
                                                    {"invalid_particles", value(diagnostics._invalid_particles)},
                                                    {"budget_dropped_particles", value(diagnostics._budget_dropped_particles)},
                                                    {"culled_emitters", value(diagnostics._culled_emitters)},
                                                    {"pending_materials", value(diagnostics._pending_materials)},
                                                    {"invalid_materials", value(diagnostics._invalid_materials)},
                                                    {"missing_resources", value(diagnostics._missing_resources)},
                                                    {"soft_depth_unavailable", value(diagnostics._soft_depth_unavailable)},
                    {"draw_sources", available ? VfxDrawSourcesValue(diagnostics._draw_sources) : AutomationValue(nullptr)},
                    {"draw_sources_truncated", value(diagnostics._draw_sources_truncated)}});
        }

        AutomationValue RenderDiagnosticsSnapshotValue(const std::shared_ptr<VfxPreviewRenderDiagnosticSnapshot> &snapshot, u64 tick)
        {
            if (snapshot == nullptr)
                return RenderDiagnosticsValue({}, false, 0u);
            std::lock_guard lock(snapshot->_mutex);
            return RenderDiagnosticsValue(snapshot->_diagnostics, snapshot->_available, tick);
        }

        String EncodeBase64(const Vector<u8> &bytes)
        {
            static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            String result;
            result.reserve(((bytes.size() + 2u) / 3u) * 4u);
            for (size_t index = 0u; index < bytes.size(); index += 3u)
            {
                const u32 first = bytes[index];
                const u32 second = index + 1u < bytes.size() ? bytes[index + 1u] : 0u;
                const u32 third = index + 2u < bytes.size() ? bytes[index + 2u] : 0u;
                const u32 value = (first << 16u) | (second << 8u) | third;
                result += kAlphabet[(value >> 18u) & 0x3fu];
                result += kAlphabet[(value >> 12u) & 0x3fu];
                result += index + 1u < bytes.size() ? kAlphabet[(value >> 6u) & 0x3fu] : '=';
                result += index + 2u < bytes.size() ? kAlphabet[value & 0x3fu] : '=';
            }
            return result;
        }

        AutomationObject LegacyDiagnosticsObject(const ECS::VfxRuntimeSnapshot &runtime)
        {
            const bool counts_available = !runtime._gpu_backend || runtime._gpu_counts_available;
            const auto count = [&](auto value) { return counts_available ? AutomationValue(value) : AutomationValue(nullptr); };
            AutomationArray emitters;
            for (const ECS::VfxEmitterRuntimeStats &emitter : runtime._emitters)
            {
                emitters.emplace_back(AutomationObject{{"emitter_id", AutomationValue(emitter._emitter_id.ToString())},
                                                       {"alive", count(emitter._alive)},
                                                       {"capacity", AutomationValue(emitter._capacity)},
                                                       {"peak_alive", count(emitter._peak_alive)},
                                                       {"spawned", count(emitter._spawned)},
                                                       {"died", count(emitter._died)},
                                                       {"dropped_spawn", count(emitter._dropped_spawn)},
                                                       {"allocated_bytes", count(emitter._allocated_bytes)},
                                                       {"emission_elapsed", AutomationValue(emitter._emission_elapsed)},
                                                       {"emitting", AutomationValue(emitter._emitting)}});
            }
            const VfxSimulationDiagnostics &diagnostics = runtime._diagnostics;
            return {{"parameters", VfxParameterValues(runtime._parameters)},
                    {"parameter_scope", AutomationValue("ephemeral_instance_step_boundary")},
                    {"available", AutomationValue(runtime._available)},
                    {"source", AutomationValue(runtime._gpu_backend ? "gpu" : "cpu")}, {"counts_available", AutomationValue(counts_available)},
                    {"component_enabled", AutomationValue(runtime._component_enabled)},
                    {"error_code", AutomationValue(runtime._error_code)},
                    {"error_message", AutomationValue(runtime._error_message)},
                    {"state", AutomationValue(PlaybackStateName(runtime._state))},
                    {"simulation_time", AutomationValue(runtime._simulation_time)},
                    {"tick", AutomationValue(diagnostics._tick)},
                    {"asset_guid", AutomationValue(runtime._asset_guid.ToString())},
                    {"asset_revision", AutomationValue(runtime._asset_revision)},
                    {"snapshot_revision", AutomationValue(runtime._snapshot_revision)},
                    {"playback_speed", AutomationValue(runtime._playback_speed)},
                    {"alive", count(diagnostics._alive)},
                    {"spawn_requested", count(diagnostics._spawned + diagnostics._dropped_spawn)},
                    {"spawn_scope", AutomationValue("cumulative")},
                    {"spawned", count(diagnostics._spawned)},
                    {"died", count(diagnostics._died)},
                    {"dropped_spawn", count(diagnostics._dropped_spawn)},
                    {"peak_alive", count(diagnostics._peak_alive)},
                    {"allocated_bytes", count(diagnostics._allocated_bytes)},
                    {"particle_stride", count(diagnostics._particle_stride)},
                    {"trail_points", count(diagnostics._trail_points)},
                    {"trail_capacity", count(diagnostics._trail_capacity)},
                    {"trail_allocated_bytes", count(diagnostics._trail_allocated_bytes)},
                    {"trail_dropped_points", count(diagnostics._trail_dropped_points)},
                    {"invalid_particles", count(diagnostics._invalid_particles)},
                    {"invalid_inputs", AutomationValue(diagnostics._invalid_inputs)},
                    {"budget_dropped_steps", AutomationValue(diagnostics._budget_dropped_steps)},
                    {"dropped_time", AutomationValue(diagnostics._dropped_time)},
                    {"last_error_code", AutomationValue(diagnostics._last_error_code)},
                    {"last_error_path", AutomationValue(diagnostics._last_error_path)},
                    {"emitters", AutomationValue(std::move(emitters))}};
        }
        AutomationObject DiagnosticsObject(const ECS::VfxRuntimeSnapshot &runtime)
        {
            auto output = LegacyDiagnosticsObject(runtime);
            if (runtime._gpu_backend)
                AppendVfxGpuTelemetry(output, runtime);
            else
                AppendVfxCompositionFields(output, runtime);
            return output;
        }
    } // namespace

    struct AutomationVfxPreviewService::PreviewSession
    {
        u64 _id = 0u;
        Ref<VfxPreview> _preview;
        VfxPreviewSettings _settings;
        std::shared_ptr<VfxPreviewRenderDiagnosticSnapshot> _last_render_diagnostics;
        u64 _last_render_tick = 0u;
    };

    struct AutomationVfxPreviewService::CaptureJob
    {
        struct CapturedFrame
        {
            f64 _requested_time = 0.0;
            f64 _actual_time = 0.0;
            u64 _tick = 0u;
            u64 _asset_revision = 0u;
            u64 _snapshot_revision = 0u;
            u64 _render_frame = 0u;
            u64 _seed = 0u;
            f32 _fixed_step = 1.0f / 60.0f;
            f32 _playback_speed = 1.0f;
            String _background;
            f32 _exposure_ev = 0.0f;
            u16 _width = 0u;
            u16 _height = 0u;
            Render::EAntiAliasing _anti_aliasing = Render::EAntiAliasing::kNone;
            bool _seed_override = false;
            bool _camera_auto_fit = true;
            bool _ground = false;
            f32 _camera_fov = 60.0f;
            Vector3f _camera_position{0.0f, 0.0f, -8.0f};
            Vector3f _camera_target{0.0f, 0.0f, 0.0f};
            Vector3f _emitter_position{0.0f, 0.0f, 0.0f};
            Vector3f _emitter_velocity{0.0f, 0.0f, 0.0f};
            Vector3f _emitter_rotation_radians{0.0f, 0.0f, 0.0f};
            Vector<Guid> _isolate_emitter_ids;
            std::filesystem::path _image_path;
            AutomationObject _diagnostics;
            AutomationValue _render_diagnostics;
        };

        u64 _id = 0u;
        u64 _preview_id = 0u;
        u64 _preview_generation = 0u;
        Ref<VfxPreview> _preview;
        Vector<f64> _requested_times;
        Vector<CapturedFrame> _frames;
        u32 _frame_index = 0u;
        u64 _request_frame = 0u;
        bool _resume_after_capture = false;
        bool _gpu_current_capture = false;
        bool _render_submitted = false;
        std::shared_ptr<std::atomic<u8>> _capture_result = std::make_shared<std::atomic<u8>>(0u);
        std::shared_ptr<std::atomic<u64>> _render_frame = std::make_shared<std::atomic<u64>>(0u);
        std::shared_ptr<VfxPreviewRenderDiagnosticSnapshot> _render_diagnostics = std::make_shared<VfxPreviewRenderDiagnosticSnapshot>();
        Render::ImageCaptureSessionId _image_session_id = 0u;
        CaptureJob::CapturedFrame _pending_frame;
        bool _has_pending_frame = false;
        CaptureState _state = CaptureState::kSeeking;
        std::filesystem::path _output_directory;
        std::filesystem::path _project_root;
        String _error_code;
        String _error_message;
    };

    struct AutomationVfxPreviewService::State
    {
        std::unordered_map<u64, PreviewSession> _sessions;
        std::unordered_map<u64, CaptureJob> _captures;
        u64 _next_session_id = 1u;
        u64 _next_capture_id = 1u;
        String _project_root;
        bool _shutdown = false;
    };

    AutomationVfxPreviewService::AutomationVfxPreviewService() : _state(std::make_unique<State>()) {}

    AutomationVfxPreviewService::~AutomationVfxPreviewService()
    {
        Shutdown();
    }

    void AutomationVfxPreviewService::Register(EditorAutomationRegistry &registry)
    {
        {
            AutomationMethodDesc desc;
            desc._requires_frontend_upload = true;
            desc._name = "vfx.preview";
            desc._description = "Create and control an isolated VFX preview. Limits: two sessions, 512x512, 30 seconds, fixed step [1/240,1/15].";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._run_mode = EAutomationRunMode::kAny;
            AutomationParamDesc &action = desc._input_schema.AddParam("action",
                    "create, play, pause, restart, stop, stop_clear, trigger, seek, step, set_camera, set_filter, set_parameter, clear_parameter or close.",
                                                                      EAutomationValueType::kEnum, true);
            action._enum_values = {"create", "play", "pause", "restart", "stop", "stop_clear", "trigger", "seek", "step", "set_camera", "set_filter",
                                   "set_parameter", "clear_parameter", "close"};
            desc._input_schema.AddParam("session_id", "Preview session id for controls.", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("asset_guid", "Registered VFX asset to preview.", EAutomationValueType::kGuid);
            desc._input_schema.AddParam("event_id", "Stable gameplay event GUID; trigger only, queued for the next simulation step.",
                                        EAutomationValueType::kGuid);
            desc._input_schema.AddParam("parameter_id",
                                        "Stable public parameter GUID for set/clear. Ephemeral instance override, committed at a simulation step.",
                                        EAutomationValueType::kGuid);
            desc._input_schema.AddParam("value", "Typed value matching asset parameter (float/vector3/linear RGBA/bool); set_parameter only.",
                                        EAutomationValueType::kAny);
            desc._input_schema.AddParam("parameter_overrides", "Create-only array of {parameter_id,value}, validated against the pinned asset.",
                                        EAutomationValueType::kObject, false, true);
            desc._input_schema.AddParam("seed", "Deterministic unsigned 64-bit simulation seed.", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("playback_speed", "Playback multiplier in [0,64].", EAutomationValueType::kFloat).SetRange(0.0, 64.0);
            desc._input_schema.AddParam("resolution", "Render target [width,height], each in [8,512].", EAutomationValueType::kVector);
            desc._input_schema.AddParam("fixed_step", "Simulation tick in [1/240,1/15] seconds.", EAutomationValueType::kFloat)
                .SetRange(1.0 / 240.0, 1.0 / 15.0);
            desc._input_schema.AddParam("time", "Seek time in [0,30] seconds.", EAutomationValueType::kFloat).SetRange(0.0, 30.0);
            desc._input_schema.AddParam("steps", "Number of manual ticks in [1,120].", EAutomationValueType::kInteger).SetRange(1.0, 120.0);
            AutomationParamDesc &camera = desc._input_schema.AddParam("camera", "auto_fit or fixed camera.", EAutomationValueType::kEnum);
            camera._enum_values = {"auto_fit", "fixed"};
            desc._input_schema
                .AddParam("camera_position", "Fixed camera position [x,y,z] relative to initial emitter origin; capture metadata reports world coordinates. "
                                             "Fixed camera does not follow emitter_velocity; components in [-100000,100000].",
                          EAutomationValueType::kVector)
                .SetRange(-100000.0, 100000.0);
            desc._input_schema
                .AddParam("camera_target", "Fixed camera target [x,y,z] relative to initial emitter origin; capture metadata reports world coordinates. "
                                           "Fixed camera does not follow emitter_velocity; components in [-100000,100000].",
                          EAutomationValueType::kVector)
                .SetRange(-100000.0, 100000.0);
            desc._input_schema
                .AddParam("emitter_position", "Preview emitter position [x,y,z] with components in [-100000,100000].", EAutomationValueType::kVector)
                .SetRange(-100000.0, 100000.0);
            desc._input_schema
                .AddParam("emitter_rotation_degrees", "Preview emitter Euler rotation [x,y,z] in [-3600,3600] degrees.", EAutomationValueType::kVector)
                .SetRange(-3600.0, 3600.0);
            desc._input_schema.AddParam("emitter_velocity", "Preview-only world velocity [x,y,z] in units/s, sampled at simulation ticks; create only.",
                                       EAutomationValueType::kVector).SetRange(-1000.0, 1000.0);
            desc._input_schema.AddParam("camera_fov", "Perspective field of view in [10,120] degrees.", EAutomationValueType::kFloat).SetRange(10.0, 120.0);
            desc._input_schema.AddParam("exposure_ev", "Fixed preview exposure in [-16,16] EV.", EAutomationValueType::kFloat).SetRange(-16.0, 16.0);
            AutomationParamDesc &anti_aliasing = desc._input_schema.AddParam("anti_aliasing", "none or taa.", EAutomationValueType::kEnum);
            anti_aliasing._enum_values = {"none", "taa"};
            AutomationParamDesc &background =
                desc._input_schema.AddParam("background", "dark, black or light (opaque PNG backgrounds).", EAutomationValueType::kEnum);
            background._enum_values = {"dark", "black", "light"};
            desc._input_schema.AddParam("ground", "Show the optional preview ground reference.", EAutomationValueType::kBool);
            desc._input_schema.AddParam("isolate_emitter_ids", "Render-only emitter GUID filter; simulation remains complete.", EAutomationValueType::kGuid,
                                        false, true);
            registry.Register("vfx.preview", std::move(desc),
                              [this](EditorAutomationContext &, const AutomationObject &arguments) { return HandlePreview(arguments); });
        }
        {
            AutomationMethodDesc desc;
            desc._requires_frontend_upload = true;
            desc._name = "vfx.preview_status";
            desc._description = "Read an isolated VFX preview session status.";
            desc._permission = EAutomationPermission::kReadOnly;
            desc._input_schema.AddParam("session_id", "Preview session id.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("instance_serial", "Observation/sample node: 0=root, positive serial from children[].",
                                        EAutomationValueType::kInteger);
            registry.Register("vfx.preview_status", std::move(desc),
                              [this](EditorAutomationContext &context, const AutomationObject &arguments) { return InspectRuntime(context, arguments); });
        }
        {
            AutomationMethodDesc desc;
            desc._requires_frontend_upload = true;
            desc._name = "vfx.capture";
            desc._description = "Capture up to 16 CPU times or one GPU current preview time through the production VFX renderer. Requires safe_write and external_effect grants.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._input_schema.AddParam("session_id", "Preview session id.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("times", "CPU: ordered sample times in [0,30]s, maximum 16. GPU: a single current actual_time only (no seek).", EAutomationValueType::kFloat, true, true);
            registry.Register("vfx.capture", std::move(desc),
                              [this](EditorAutomationContext &context, const AutomationObject &arguments)
                              {
                                  if (context._policy == nullptr || !context._policy->Allows(EAutomationPermission::kExternalEffect))
                                  {
                                      AutomationError error = AutomationError::Make(AutomationErrors::kPermissionDenied,
                                                                                    "VFX capture additionally requires external_effect permission");
                                      error._details.emplace("method", AutomationValue("vfx.capture"));
                                      error._details.emplace("required_permission", AutomationValue("external_effect"));
                                      return AutomationResult::Fail(std::move(error));
                                  }
                                  return HandleCapture(arguments);
                              });
        }
        {
            AutomationMethodDesc desc;
            desc._requires_frontend_upload = true;
            desc._name = "vfx.capture_status";
            desc._description = "Read VFX capture progress and manifest metadata.";
            desc._permission = EAutomationPermission::kReadOnly;
            desc._input_schema.AddParam("capture_id", "Capture id.", EAutomationValueType::kInteger, true);
            registry.Register("vfx.capture_status", std::move(desc),
                              [this](EditorAutomationContext &, const AutomationObject &arguments) { return HandleCaptureStatus(arguments); });
        }
        {
            AutomationMethodDesc desc;
            desc._requires_frontend_upload = true;
            desc._name = "vfx.capture_read";
            desc._description = "Read one completed PNG frame as bounded base64 with its simulation manifest.";
            desc._permission = EAutomationPermission::kReadOnly;
            desc._input_schema.AddParam("capture_id", "Capture id.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("frame_index", "Zero-based frame index.", EAutomationValueType::kInteger);
            desc._input_schema.AddParam("max_bytes", "Maximum PNG bytes to return; hard limit is 8 MiB.", EAutomationValueType::kInteger)
                .SetRange(1.0, static_cast<f64>(kReadLimitBytes));
            registry.Register("vfx.capture_read", std::move(desc),
                              [this](EditorAutomationContext &, const AutomationObject &arguments) { return HandleCaptureRead(arguments); });
        }
        {
            AutomationMethodDesc desc;
            desc._requires_frontend_upload = true;
            desc._name = "vfx.capture_cancel";
            desc._description = "Cancel a pending VFX capture job.";
            desc._permission = EAutomationPermission::kSafeWrite;
            desc._input_schema.AddParam("capture_id", "Capture id.", EAutomationValueType::kInteger, true);
            registry.Register("vfx.capture_cancel", std::move(desc),
                              [this](EditorAutomationContext &, const AutomationObject &arguments) { return HandleCaptureCancel(arguments); });
        }
        {
            AutomationMethodDesc desc;
            desc._requires_frontend_upload = true;
            desc._name = "vfx.sample";
            desc._description = "Copy a deterministic bounded sample of particles from a preview session (maximum 256).";
            desc._permission = EAutomationPermission::kReadOnly;
            desc._input_schema.AddParam("session_id", "Preview session id.", EAutomationValueType::kInteger, true);
            desc._input_schema.AddParam("instance_serial", "Observation/sample node: 0=root, positive serial from children[].",
                                        EAutomationValueType::kInteger);
            desc._input_schema.AddParam("emitter_id", "Optional emitter GUID filter.", EAutomationValueType::kGuid);
            desc._input_schema.AddParam("max_samples", "Requested sample count in [1,256].", EAutomationValueType::kInteger).SetRange(1.0, kMaxParticleSamples);
            AutomationParamDesc &attributes = desc._input_schema.AddParam("attributes", "position, velocity, size, color, age, lifetime or rotation.",
                                                                          EAutomationValueType::kString, false, true);
            attributes._enum_values = {"position", "velocity", "size", "color", "age", "lifetime", "rotation"};
            registry.Register("vfx.sample", std::move(desc),
                              [this](EditorAutomationContext &, const AutomationObject &arguments) { return HandleSample(arguments); });
        }
    }

    AutomationResult AutomationVfxPreviewService::HandlePreview(const AutomationObject &arguments)
    {
        String error;
        const auto action_it = arguments.find("action");
        if (action_it == arguments.end() || !action_it->second.IsString())
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "action is required");
        const String action = action_it->second.AsString();
        const u64 session_id = arguments.contains("session_id") ? arguments.at("session_id").AsUInt() : 0u;
        if (!Application::IsMainThread())
            return AutomationResult::Fail("main_thread_required", "VFX preview controls must run on the Editor main thread");
        if (action == "create")
        {
            if (!ProjectManager::Get().HasOpenedProject())
                return AutomationResult::Fail(AutomationErrors::kProjectNotOpen, "a project must be open to create a VFX preview");
            _state->_project_root = PathUtils::ToUtf8(ProjectManager::Get().CurrentProject().RootDirectory());
            if (!HasOnlyFields(arguments,
                               {"action", "asset_guid", "seed", "playback_speed", "resolution", "fixed_step", "camera", "camera_position", "camera_target",
                                "emitter_position", "emitter_velocity", "emitter_rotation_degrees", "camera_fov", "exposure_ev", "anti_aliasing",
                                "background", "ground",
                                "isolate_emitter_ids", "parameter_overrides"},
                               error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            if (_state->_sessions.size() >= kMaxPreviewSessions)
                return AutomationResult::Fail("preview_session_limit", "at most two VFX preview sessions can be active; close an existing session first");
            Guid asset_guid;
            if (!ReadAssetGuid(arguments, asset_guid, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidGuid, std::move(error));
            auto &resources = AssetSystem::Get();
            const auto registered_asset = resources.Database().Find(asset_guid);
            if (!registered_asset)
                return AutomationResult::Fail(AutomationErrors::kAssetNotFound, "VFX asset metadata is not registered");
            if (registered_asset->_type != VfxAsset::StaticType())
                return AutomationResult::Fail(AutomationErrors::kInvalidType, "asset_guid does not identify a VFX asset");
            Ref<VfxAsset> loaded_asset = resources.LoadSnapshot<VfxAsset>(asset_guid);
            if (loaded_asset == nullptr)
                return AutomationResult::Fail("asset_pending", "VFX asset snapshot is not ready; retry preview creation");
            auto handle = resources.GetHandle<VfxAsset>(asset_guid);
            Ref<const VfxAsset> asset = handle.Resolve();
            if (asset == nullptr)
                return AutomationResult::Fail("asset_pending", "VFX asset snapshot is not published; retry preview creation");

            VfxPreviewSettings settings;
            settings._width = 512u;
            settings._height = 512u;
            if (!ReadResolution(arguments, settings._width, settings._height, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            const auto seed_it = arguments.find("seed");
            if (seed_it != arguments.end())
            {
                if (!seed_it->second.IsInt())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "seed must be a nonnegative 64-bit integer");
                const auto *signed_seed = std::get_if<i64>(&seed_it->second.StorageRef());
                if (signed_seed != nullptr && *signed_seed < 0)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "seed must be nonnegative");
                settings._seed = seed_it->second.AsUInt();
                settings._use_seed_override = true;
            }
            const f64 playback_speed = ReadFloatMember(arguments, "playback_speed", settings._playback_speed);
            if (!std::isfinite(playback_speed) || playback_speed < 0.0 || playback_speed > 64.0)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "playback_speed must be finite and in [0,64]");
            settings._playback_speed = static_cast<f32>(playback_speed);
            if (const auto fixed_step = arguments.find("fixed_step"); fixed_step != arguments.end())
            {
                const f64 value = fixed_step->second.AsFloat();
                if (!std::isfinite(value) || value < 1.0 / 240.0 || value > 1.0 / 15.0)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "fixed_step must be finite and in [1/240,1/15]");
                settings._fixed_step = static_cast<f32>(value);
            }
            const String camera = ReadStringMember(arguments, "camera", "auto_fit");
            if (camera != "auto_fit" && camera != "fixed")
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "camera must be auto_fit or fixed");
            settings._camera_auto_fit = camera == "auto_fit";
            if (!ReadFiniteVector(arguments, "camera_position", settings._camera_position, error) ||
                !ReadFiniteVector(arguments, "camera_target", settings._camera_target, error) ||
                !ReadFiniteVector(arguments, "emitter_position", settings._emitter_position, error) ||
                !ReadFiniteVector(arguments, "emitter_velocity", settings._emitter_velocity, error, 1000.0))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            if (std::abs(settings._emitter_velocity.x) > 1000.0f || std::abs(settings._emitter_velocity.y) > 1000.0f ||
                std::abs(settings._emitter_velocity.z) > 1000.0f)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "emitter_velocity components must be within [-1000,1000] units/s");
            Vector3f emitter_rotation_degrees{0.0f, 0.0f, 0.0f};
            if (!ReadFiniteVector(arguments, "emitter_rotation_degrees", emitter_rotation_degrees, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            if (std::abs(emitter_rotation_degrees.x) > 3600.0f || std::abs(emitter_rotation_degrees.y) > 3600.0f ||
                std::abs(emitter_rotation_degrees.z) > 3600.0f)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "emitter_rotation_degrees components must be within [-3600,3600]");
            constexpr f32 kDegreesToRadians = 0.017453292519943295769f;
            settings._emitter_rotation_radians = emitter_rotation_degrees * kDegreesToRadians;
            const f64 fov = ReadFloatMember(arguments, "camera_fov", settings._camera_fov);
            const f64 exposure = ReadFloatMember(arguments, "exposure_ev", settings._exposure_ev);
            if (!std::isfinite(fov) || fov < 10.0 || fov > 120.0 || !std::isfinite(exposure) || exposure < -16.0 || exposure > 16.0)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "camera_fov/exposure_ev is outside its declared range");
            settings._camera_fov = static_cast<f32>(fov);
            settings._exposure_ev = static_cast<f32>(exposure);
            const String background = ReadStringMember(arguments, "background", "dark");
            settings._background_name = background;
            if (background == "dark")
                settings._background = {0.035f, 0.035f, 0.045f, 1.0f};
            else if (background == "black")
                settings._background = {0.0f, 0.0f, 0.0f, 1.0f};
            else if (background == "light")
                settings._background = {0.8f, 0.8f, 0.8f, 1.0f};
            else
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unsupported preview background");
            const String anti_aliasing = ReadStringMember(arguments, "anti_aliasing", "none");
            if (anti_aliasing == "taa")
                settings._anti_aliasing = Render::EAntiAliasing::kTAA;
            else if (anti_aliasing != "none")
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "anti_aliasing must be none or taa");
            settings._ground = ReadBoolMember(arguments, "ground", false);
            if (const auto filter = arguments.find("isolate_emitter_ids"); filter != arguments.end())
                for (const AutomationValue &value : filter->second.AsArray())
                {
                    Guid emitter_id(value.AsString());
                    if (!value.IsString() || !emitter_id.IsValid() || emitter_id.IsEmpty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "isolate_emitter_ids items must be nonempty GUID strings");
                    settings._isolate_emitter_ids.push_back(std::move(emitter_id));
                }

            if (const auto overrides = arguments.find("parameter_overrides"); overrides != arguments.end())
            {
                if (!overrides->second.IsArray() || overrides->second.AsArray().size() > 64u)
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "parameter_overrides must be an array with at most 64 entries");
                for (const auto &value: overrides->second.AsArray())
                {
                    if (!value.IsObject() || !HasOnlyFields(value.AsObject(), {"parameter_id", "value"}, error) ||
                        !value.AsObject().contains("parameter_id") || !value.AsObject().at("parameter_id").IsString() ||
                        !value.AsObject().contains("value"))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "override requires only parameter_id and typed value");
                    const Guid id(value.AsObject().at("parameter_id").AsString());
                    if (!id.IsValid() || id.IsEmpty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "override parameter_id must be a nonempty GUID");
                    settings._parameter_overrides.push_back({id, AutomationJson::Write(value.AsObject().at("value"))});
                }
            }

            Ref<VfxPreview> preview =
                VfxPreview::Create(registered_asset->_guid, AssetSystem::Get().Authoring().EditState(registered_asset->_guid)._revision,
                                   asset, handle.GetRevision(), settings, error);
            if (preview == nullptr)
                return AutomationResult::Fail("preview_create_failed", error.empty() ? "failed to create independent VFX preview" : std::move(error));
            const u64 id = _state->_next_session_id++;
            _state->_sessions.emplace(id, PreviewSession{id, std::move(preview), std::move(settings)});
            return AutomationResult::Ok(BuildPreviewStatus(_state->_sessions.at(id)));
        }
        auto found = _state->_sessions.find(session_id);
        if (found == _state->_sessions.end())
            return AutomationResult::Fail("preview_session_not_found", "preview session_id is unknown or closed");
        if (RefreshSessionRevision(found->second) && action != "close")
            CancelCapturesForSession(session_id, "asset revision changed while preview session was pinned");
        if (action != "close" && found->second._preview->GetStatus()._stale)
            return AutomationResult::Fail("preview_stale", "the pinned asset snapshot changed; close and create a new preview session");
        if (action == "close")
        {
            if (!HasOnlyFields(arguments, {"action", "session_id"}, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            CancelCapturesForSession(session_id, "preview session was closed");
            found->second._preview->Close();
            _state->_sessions.erase(found);
            return AutomationResult::Ok(AutomationValue(AutomationObject{{"session_id", AutomationValue(session_id)}, {"state", AutomationValue("closed")}}));
        }
        if (action == "trigger" || action == "stop" || action == "stop_clear")
        {
            const bool trigger = action == "trigger";
            if (!HasOnlyFields(arguments, trigger ? std::initializer_list<StringView>{"action", "session_id", "event_id"} :
                                                   std::initializer_list<StringView>{"action", "session_id"}, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            Guid event_id;
            if (trigger)
            {
                const auto event = arguments.find("event_id");
                if (event == arguments.end() || !event->second.IsString() || !VfxAutomationGuidText(event->second.AsString()))
                    return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "trigger requires a nonempty gameplay event_id");
                event_id = Guid(event->second.AsString());
            }
            const bool success = trigger ? found->second._preview->Trigger(event_id, error) :
                                           found->second._preview->Stop(action == "stop_clear", error);
            if (!success)
                return AutomationResult::Fail("preview_control_failed", std::move(error));
            CancelCapturesForSession(session_id, "preview child control changed capture playback state");
            return AutomationResult::Ok(BuildPreviewStatus(found->second));
        }
        if (action == "set_parameter" || action == "clear_parameter")
        {
            if (!HasOnlyFields(arguments, {"action", "session_id", "parameter_id", "value"}, error) ||
                !arguments.contains("parameter_id") || !arguments.at("parameter_id").IsString() ||
                (action == "set_parameter" ? !arguments.contains("value") : arguments.contains("value")))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "parameter control requires parameter_id and value only for set_parameter");
            const Guid id(arguments.at("parameter_id").AsString());
            if (!id.IsValid() || id.IsEmpty())
                return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "parameter_id must be a nonempty GUID");
            const bool success = action == "set_parameter" ?
                    found->second._preview->SetParameter(id, AutomationJson::Write(arguments.at("value")), error) :
                    found->second._preview->ClearParameter(id, error);
            if (!success)
                return AutomationResult::Fail("preview_parameter_rejected", std::move(error));
            found->second._settings._parameter_overrides = found->second._preview->GetSettings()._parameter_overrides;
            CancelCapturesForSession(session_id, "preview parameters changed during capture");
            return AutomationResult::Ok(BuildPreviewStatus(found->second));
        }
        if (action == "set_camera")
        {
            if (!HasOnlyFields(arguments, {"action", "session_id", "camera", "camera_position", "camera_target", "camera_fov", "exposure_ev"}, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            VfxPreviewSettings settings = found->second._settings;
            const String camera = ReadStringMember(arguments, "camera", settings._camera_auto_fit ? "auto_fit" : "fixed");
            if (camera != "auto_fit" && camera != "fixed")
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "camera must be auto_fit or fixed");
            settings._camera_auto_fit = camera == "auto_fit";
            if (!ReadFiniteVector(arguments, "camera_position", settings._camera_position, error) ||
                !ReadFiniteVector(arguments, "camera_target", settings._camera_target, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            const f64 fov = ReadFloatMember(arguments, "camera_fov", settings._camera_fov);
            const f64 exposure = ReadFloatMember(arguments, "exposure_ev", settings._exposure_ev);
            if (!std::isfinite(fov) || fov < 10.0 || fov > 120.0 || !std::isfinite(exposure) || exposure < -16.0 || exposure > 16.0)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "camera_fov/exposure_ev is outside its declared range");
            settings._camera_fov = static_cast<f32>(fov);
            settings._exposure_ev = static_cast<f32>(exposure);
            if (!found->second._preview->SetCamera(settings, error))
                return AutomationResult::Fail("preview_camera_update_failed", std::move(error));
            found->second._settings = std::move(settings);
            CancelCapturesForSession(session_id, "preview camera changed during capture");
            return AutomationResult::Ok(BuildPreviewStatus(found->second));
        }
        if (action == "set_filter")
        {
            if (!HasOnlyFields(arguments, {"action", "session_id", "isolate_emitter_ids"}, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            Vector<Guid> emitter_ids;
            if (const auto filter = arguments.find("isolate_emitter_ids"); filter != arguments.end())
                for (const AutomationValue &value : filter->second.AsArray())
                {
                    Guid emitter_id(value.AsString());
                    if (!value.IsString() || !emitter_id.IsValid() || emitter_id.IsEmpty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "isolate_emitter_ids items must be nonempty GUID strings");
                    emitter_ids.push_back(std::move(emitter_id));
                }
            if (!found->second._preview->SetFilter(std::move(emitter_ids), error))
                return AutomationResult::Fail("preview_filter_update_failed", std::move(error));
            CancelCapturesForSession(session_id, "preview emitter filter changed during capture");
            return AutomationResult::Ok(BuildPreviewStatus(found->second));
        }
        if (!HasOnlyFields(arguments, {"action", "session_id", "time", "steps"}, error))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
        Ref<VfxPreview> &preview = found->second._preview;
        f64 seek_time = -1.0;
        u64 step_count = 0u;
        if (action == "play" || action == "pause" || action == "restart")
        {
            if (!HasOnlyFields(arguments, {"action", "session_id"}, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
        }
        else if (action == "seek")
        {
            if (!HasOnlyFields(arguments, {"action", "session_id", "time"}, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            seek_time = ReadFloatMember(arguments, "time", -1.0);
            if (!std::isfinite(seek_time) || seek_time < 0.0 || seek_time > 30.0)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "time must be finite and in [0,30]");
        }
        else if (action == "step")
        {
            if (!HasOnlyFields(arguments, {"action", "session_id", "steps"}, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
            step_count = arguments.contains("steps") ? arguments.at("steps").AsUInt() : 1u;
            if (step_count == 0u || step_count > 120u)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "steps must be in [1,120]");
        }
        else
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown vfx.preview action");

        CancelCapturesForSession(session_id, "preview control changed capture playback state");
        bool succeeded = false;
        if (action == "play")
            succeeded = preview->Play(error);
        else if (action == "pause")
            succeeded = preview->Pause(error);
        else if (action == "restart")
            succeeded = preview->Restart(error);
        else if (action == "seek")
        {
            succeeded = preview->Seek(seek_time, error);
            if (succeeded)
                CancelCapturesForSession(session_id, "preview generation changed during seek");
        }
        else if (action == "step")
        {
            for (u64 step = 0u; step < step_count; ++step)
                if (!(succeeded = preview->Step(error)))
                    break;
        }
        if (!succeeded)
            return AutomationResult::Fail("preview_control_failed", error.empty() ? "preview control was rejected" : std::move(error));
        return AutomationResult::Ok(BuildPreviewStatus(found->second));
    }

    AutomationResult AutomationVfxPreviewService::HandleCapture(const AutomationObject &arguments)
    {
        String error;
        if (!HasOnlyFields(arguments, {"session_id", "times"}, error))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
        if (!Application::IsMainThread())
            return AutomationResult::Fail("main_thread_required", "VFX capture must be queued on the Editor main thread");
        const u64 preview_id = arguments.at("session_id").AsUInt();
        auto preview_it = _state->_sessions.find(preview_id);
        if (preview_it == _state->_sessions.end())
            return AutomationResult::Fail("preview_session_not_found", "preview session_id is unknown or closed");
        if (RefreshSessionRevision(preview_it->second))
            CancelCapturesForSession(preview_id, "asset revision changed while preview session was pinned");
        if (preview_it->second._preview->GetStatus()._stale)
            return AutomationResult::Fail("preview_stale", "the pinned asset snapshot changed; create a new preview session");
        const auto times_it = arguments.find("times");
        if (times_it == arguments.end() || !times_it->second.IsArray() || times_it->second.AsArray().empty() ||
            times_it->second.AsArray().size() > kMaxCaptureSamples)
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "times must contain between one and sixteen values");
        const auto &times = times_it->second.AsArray();
        const auto preview_status = preview_it->second._preview->GetStatus();
        for (const AutomationValue &time : times)
            if (!time.IsNumber() || !std::isfinite(time.AsFloat()) || time.AsFloat() < 0.0 ||
                (!preview_status._runtime._gpu_backend && time.AsFloat() > 30.0))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "capture time must be finite, nonnegative; CPU seek range is [0,30] seconds");
        for (const auto &[id, job] : _state->_captures)
        {
            (void)id;
            if (job._state == CaptureState::kSeeking || job._state == CaptureState::kCapturing)
                return AutomationResult::Fail(AutomationErrors::kCaptureBusy, "only one VFX capture job can run at a time");
        }
        if (_state->_project_root.empty())
            return AutomationResult::Fail(AutomationErrors::kProjectNotOpen, "a project must be open to retain VFX capture artifacts");

        CaptureJob job;
        job._id = _state->_next_capture_id++;
        job._preview_id = preview_id;
        job._preview = preview_it->second._preview;
        job._gpu_current_capture = preview_status._runtime._gpu_backend;
        if (job._gpu_current_capture && (times.size() != 1u || std::abs(times.front().AsFloat() - preview_status._actual_time) > 1e-6))
            return AutomationResult::Fail("gpu_preview_seek_unsupported", "GPU capture accepts exactly one current actual_time; arbitrary seek is unsupported");
        job._resume_after_capture = preview_status._playback_state == EVfxInstanceState::kPlaying;
        job._request_frame = Application::Get().GetFrameCount();
        for (const AutomationValue &time : times)
            job._requested_times.push_back(time.AsFloat());
        job._output_directory = PathUtils::FromUtf8(_state->_project_root) / "Saved" / "Automation" / "VfxPreview" / std::format("capture_{}", job._id);
        job._project_root = PathUtils::FromUtf8(_state->_project_root);
        if (!IsOwnedCaptureDirectory(job._project_root, job._output_directory, job._id))
            return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "VFX capture path is outside the project Automation directory");
        if (!job._gpu_current_capture && !job._preview->Seek(job._requested_times.front(), error))
            return AutomationResult::Fail("preview_seek_failed", error.empty() ? "failed to seek preview for capture" : std::move(error));
        const EVfxInstanceState initial_state = job._preview->GetStatus()._playback_state;
        if ((initial_state == EVfxInstanceState::kPlaying || initial_state == EVfxInstanceState::kDraining) && !job._preview->Pause(error))
            return AutomationResult::Fail("preview_pause_failed", error.empty() ? "failed to freeze preview for capture" : std::move(error));
        job._preview_generation = job._preview->GetGeneration();
        const u64 id = job._id;
        _state->_captures.emplace(id, std::move(job));
        PruneCaptures();
        return AutomationResult::Ok(BuildCaptureStatus(_state->_captures.at(id)));
    }

    void AutomationVfxPreviewService::Tick()
    {
        if (_state == nullptr || _state->_shutdown || !Application::IsMainThread() ||
            !Render::FrameResourceManager::IsFrontendUploadPhaseOpen())
            return;
        const String active_root =
            ProjectManager::Get().HasOpenedProject() ? PathUtils::ToUtf8(ProjectManager::Get().CurrentProject().RootDirectory()) : String{};
        if (active_root != _state->_project_root)
        {
            Shutdown();
            _state->_shutdown = false;
            _state->_project_root = active_root;
            return;
        }
        String error;
        const f32 delta_time = std::clamp(TimeMgr::s_delta_time, 0.0f, 0.25f);
        for (auto &[id, session] : _state->_sessions)
        {
            if (RefreshSessionRevision(session))
                CancelCapturesForSession(id, "asset revision changed while preview session was pinned");
            if (session._preview->GetStatus()._stale)
                continue;
            const bool awaiting_capture = std::any_of(_state->_captures.begin(), _state->_captures.end(),
                                                      [id](const auto &entry)
                                                      {
                                                          const CaptureJob &job = entry.second;
                                                          return job._preview_id == id && job._state == CaptureState::kCapturing;
                                                      });
            if (awaiting_capture)
                continue;
            if (!session._preview->Update(delta_time, error))
                LOG_WARNING("VFX preview update failed: {}", error);
        }
        for (auto &[id, job] : _state->_captures)
        {
            (void)id;
            if (job._state != CaptureState::kSeeking && job._state != CaptureState::kCapturing)
                continue;
            if (!job._preview->IsGenerationCurrent(job._preview_generation))
            {
                FailCapture(job, "preview_generation_changed", "preview changed or closed while capture was in progress", true);
                continue;
            }
            const u64 frame = Application::Get().GetFrameCount();
            if (frame > job._request_frame && frame - job._request_frame > kCaptureTimeoutFrames)
            {
                FailCapture(job, AutomationErrors::kTimeout, "VFX preview capture timed out", true);
                continue;
            }
            if (job._state == CaptureState::kSeeking)
            {
                const VfxPreviewStatus preview_status = job._preview->GetStatus();
                if (!job._gpu_current_capture)
                {
                    if (preview_status._seek_state == EVfxPreviewSeekState::kFailed || preview_status._seek_state == EVfxPreviewSeekState::kCancelled)
                    {
                        FailCapture(job, "preview_seek_failed", preview_status._error.empty() ? "preview seek failed" : preview_status._error, true);
                        continue;
                    }
                    if (preview_status._seek_state != EVfxPreviewSeekState::kCompleted)
                        continue;
                }
                String pause_error;
                if ((preview_status._playback_state == EVfxInstanceState::kPlaying || preview_status._playback_state == EVfxInstanceState::kDraining) &&
                    !job._preview->Pause(pause_error))
                {
                    FailCapture(job, "preview_pause_failed", std::move(pause_error), true);
                    continue;
                }
                BeginFrameCapture(job, preview_status);
                continue;
            }
            const u8 render_result = job._capture_result->load(std::memory_order_acquire);
            if (render_result == 1u)
            {
                job._capture_result->store(0u, std::memory_order_release);
                job._render_submitted = false;
                SubmitFrameRender(job);
                continue;
            }
            else if (render_result == 3u)
            {
                job._pending_frame._render_diagnostics = RenderDiagnosticsSnapshotValue(job._render_diagnostics, job._pending_frame._tick);
                if (const auto session = _state->_sessions.find(job._preview_id); session != _state->_sessions.end())
                {
                    session->second._last_render_diagnostics = job._render_diagnostics;
                    session->second._last_render_tick = job._pending_frame._tick;
                }
                FailCapture(job, "vfx_render_not_ready", "VFX material or texture resources are missing or invalid", true);
                continue;
            }
            if (!job._render_submitted)
            {
                SubmitFrameRender(job);
                continue;
            }
            const Render::ImageCaptureStatus image_status = Render::ImageCaptureService::GetStatus(job._image_session_id);
            if (image_status._state == Render::EImageCaptureState::kFailed)
            {
                FailCapture(job, "capture_failed", image_status._error.empty() ? "image capture failed" : image_status._error, false);
                continue;
            }
            if (image_status._state == Render::EImageCaptureState::kCancelled)
            {
                FailCapture(job, AutomationErrors::kCancelled, "image capture was cancelled", false);
                continue;
            }
            if (image_status._state != Render::EImageCaptureState::kCompleted)
                continue;
            const std::filesystem::path image_path =
                job._output_directory / std::format("sample_{:02}", job._frame_index) / std::format("session_{}", job._image_session_id) / "capture_0000.png";
            std::ifstream image_file(image_path, std::ios::binary);
            std::array<u8, 8> png_signature{};
            const bool valid_png = image_file && image_file.read(reinterpret_cast<char *>(png_signature.data()), 8) &&
                                   png_signature == std::array<u8, 8>{137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
            if (!valid_png || !job._has_pending_frame)
            {
                FailCapture(job, "capture_image_invalid", "ImageCaptureService completed without a valid PNG frame", false);
                continue;
            }
            job._pending_frame._image_path = image_path;
            job._pending_frame._render_frame = job._render_frame->load(std::memory_order_acquire);
            job._pending_frame._render_diagnostics = RenderDiagnosticsSnapshotValue(job._render_diagnostics, job._pending_frame._tick);
            if (const auto session = _state->_sessions.find(job._preview_id); session != _state->_sessions.end())
            {
                session->second._last_render_diagnostics = job._render_diagnostics;
                session->second._last_render_tick = job._pending_frame._tick;
            }
            job._frames.push_back(std::move(job._pending_frame));
            job._has_pending_frame = false;
            Render::ImageCaptureService::ReleaseSession(job._image_session_id);
            job._image_session_id = 0u;
            ++job._frame_index;
            if (job._frame_index >= job._requested_times.size())
            {
                job._state = CaptureState::kCompleted;
                if (job._resume_after_capture)
                {
                    String resume_error;
                    job._preview->Play(resume_error);
                }
                continue;
            }
            String seek_error;
            if (!job._preview->Seek(job._requested_times[job._frame_index], seek_error))
            {
                FailCapture(job, "preview_seek_failed", std::move(seek_error), true);
                continue;
            }
            job._preview_generation = job._preview->GetGeneration();
            const EVfxInstanceState seek_state = job._preview->GetStatus()._playback_state;
            if ((seek_state == EVfxInstanceState::kPlaying || seek_state == EVfxInstanceState::kDraining) && !job._preview->Pause(seek_error))
            {
                FailCapture(job, "preview_pause_failed", std::move(seek_error), true);
                continue;
            }
            job._state = CaptureState::kSeeking;
            job._request_frame = frame;
        }
        PruneCaptures();
    }

    void AutomationVfxPreviewService::BeforeRender()
    {
        // RenderPipeline capture jobs are submitted on Tick/main thread and own their Scene, camera and target.
        // The preview service has no render-thread map or session mutation work.
    }

    void AutomationVfxPreviewService::Shutdown()
    {
        if (_state == nullptr || _state->_shutdown)
            return;
        _state->_shutdown = true;
        for (auto &[id, job] : _state->_captures)
        {
            (void)id;
            if (job._state == CaptureState::kSeeking || job._state == CaptureState::kCapturing)
                FailCapture(job, AutomationErrors::kCancelled, "preview service shutdown cancelled this capture", true);
        }
        for (auto &[id, session] : _state->_sessions)
        {
            (void)id;
            session._preview->Close();
        }
        _state->_sessions.clear();
    }

    AutomationResult AutomationVfxPreviewService::InspectRuntime(EditorAutomationContext &, const AutomationObject &arguments)
    {
        String error;
        if (!HasOnlyFields(arguments, {"session_id", "instance_serial"}, error))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
        if (!Application::IsMainThread())
            return AutomationResult::Fail("main_thread_required", "VFX preview inspection must run on the Editor main thread");
        const auto id_it = arguments.find("session_id");
        if (id_it == arguments.end() || !id_it->second.IsInt())
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "session_id is required");
        const u64 id = id_it->second.AsUInt();
        const auto found = _state->_sessions.find(id);
        if (found == _state->_sessions.end())
            return AutomationResult::Fail("preview_session_not_found", "preview session_id is unknown or closed");
        RefreshSessionRevision(found->second);
        u64 instance_serial = 0u;
        if (const auto serial = arguments.find("instance_serial"); serial != arguments.end())
        {
            if (!serial->second.IsInt() || (std::holds_alternative<i64>(serial->second.StorageRef()) && serial->second.AsInt() < 0))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "instance_serial must be a nonnegative integer");
            instance_serial = serial->second.AsUInt();
        }
        VfxParticleObservation observation;
        if (!found->second._preview->Observe(observation, error, instance_serial))
            return AutomationResult::Fail("observation_unavailable", std::move(error));
        AutomationObject result = BuildPreviewStatus(found->second).AsObject();
        result.emplace("instance_serial", AutomationValue(instance_serial));
        result.emplace("composition_serial", AutomationValue(instance_serial));
        result.emplace("observation_scope", AutomationValue("selected_instance"));
        AutomationObject bounds;
        if (observation._available)
        {
            bounds.emplace("min", Vector3Value(observation._position_min));
            bounds.emplace("max", Vector3Value(observation._position_max));
        }
        result.emplace("observation", AutomationValue(AutomationObject{
                                          {"available", AutomationValue(observation._available)},
                                          {"source", AutomationValue("cpu")},
                                          {"sampled", AutomationValue(observation._sampled)},
                                          {"nonfinite_count", AutomationValue(observation._nonfinite_count)},
                                          {"bounds", observation._available ? AutomationValue(std::move(bounds)) : AutomationValue(nullptr)},
                                          {"velocity_min", observation._available ? Vector3Value(observation._velocity_min) : AutomationValue(nullptr)},
                                          {"velocity_max", observation._available ? Vector3Value(observation._velocity_max) : AutomationValue(nullptr)},
                                          {"size_min", observation._available ? Vector2Value(observation._size_min) : AutomationValue(nullptr)},
                                          {"size_max", observation._available ? Vector2Value(observation._size_max) : AutomationValue(nullptr)},
                                          {"color_min", observation._available ? Vector4Value(observation._color_min) : AutomationValue(nullptr)},
                                          {"color_max", observation._available ? Vector4Value(observation._color_max) : AutomationValue(nullptr)},
                                          {"alpha_min", observation._available ? AutomationValue(observation._color_min.w) : AutomationValue(nullptr)},
                                          {"alpha_max", observation._available ? AutomationValue(observation._color_max.w) : AutomationValue(nullptr)},
                                          {"age_min", observation._available ? AutomationValue(observation._age_min) : AutomationValue(nullptr)},
                                          {"age_max", observation._available ? AutomationValue(observation._age_max) : AutomationValue(nullptr)},
                                          {"lifetime_min", observation._available ? AutomationValue(observation._lifetime_min) : AutomationValue(nullptr)},
                                          {"lifetime_max", observation._available ? AutomationValue(observation._lifetime_max) : AutomationValue(nullptr)}}));
        result.emplace("render_diagnostics", RenderDiagnosticsSnapshotValue(found->second._last_render_diagnostics, found->second._last_render_tick));
        result.emplace("used_payload_bytes", AutomationValue(found->second._preview->GetStatus()._runtime._diagnostics._alive *
                                                             found->second._preview->GetStatus()._runtime._diagnostics._particle_stride));
        result.emplace("allocated_capacity_bytes", AutomationValue(found->second._preview->GetStatus()._runtime._diagnostics._allocated_bytes));
        result.emplace("cpu_sim_time", AutomationValue(nullptr));
        result.emplace("gpu_render_time", AutomationValue(nullptr));
        result.emplace("timings_available", AutomationValue(false));
        return AutomationResult::Ok(AutomationValue(std::move(result)));
    }

    AutomationResult AutomationVfxPreviewService::HandleCaptureStatus(const AutomationObject &arguments) const
    {
        String error;
        if (!HasOnlyFields(arguments, {"capture_id"}, error))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
        if (!Application::IsMainThread())
            return AutomationResult::Fail("main_thread_required", "VFX capture status must run on the Editor main thread");
        const auto id_it = arguments.find("capture_id");
        if (id_it == arguments.end() || !id_it->second.IsInt())
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "capture_id is required");
        const auto found = _state->_captures.find(id_it->second.AsUInt());
        if (found == _state->_captures.end())
            return AutomationResult::Fail(AutomationErrors::kCaptureNotFound, "VFX capture_id is unknown or expired");
        return AutomationResult::Ok(BuildCaptureStatus(found->second));
    }

    AutomationResult AutomationVfxPreviewService::HandleCaptureRead(const AutomationObject &arguments) const
    {
        String error;
        if (!HasOnlyFields(arguments, {"capture_id", "frame_index", "max_bytes"}, error))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
        if (!Application::IsMainThread())
            return AutomationResult::Fail("main_thread_required", "VFX capture reads must run on the Editor main thread");
        const u64 id = arguments.at("capture_id").AsUInt();
        const auto found = _state->_captures.find(id);
        if (found == _state->_captures.end())
            return AutomationResult::Fail(AutomationErrors::kCaptureNotFound, "VFX capture_id is unknown or expired");
        const CaptureJob &job = found->second;
        if (job._state != CaptureState::kCompleted)
            return AutomationResult::Fail(AutomationErrors::kCaptureNotReady, "VFX capture job has not completed");
        const u64 frame_index = arguments.contains("frame_index") ? arguments.at("frame_index").AsUInt() : 0u;
        if (frame_index >= job._frames.size())
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "frame_index is out of range");
        const u64 max_bytes = arguments.contains("max_bytes") ? arguments.at("max_bytes").AsUInt() : kReadLimitBytes;
        if (max_bytes == 0u)
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "max_bytes must be greater than zero");
        if (max_bytes > kReadLimitBytes)
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "max_bytes exceeds the 8 MiB hard limit");
        const CaptureJob::CapturedFrame &frame = job._frames[frame_index];
        if (!IsPathWithinCapture(job._project_root, job._output_directory, frame._image_path, job._id))
            return AutomationResult::Fail(AutomationErrors::kPathNotAllowed, "VFX capture image path escaped its generated artifact directory");
        std::error_code file_error;
        const u64 png_size = std::filesystem::file_size(frame._image_path, file_error);
        if (file_error)
            return AutomationResult::Fail(AutomationErrors::kCommandFailed, "capture image is unavailable: " + file_error.message());
        if (png_size > max_bytes)
            return AutomationResult::Fail(AutomationErrors::kArtifactTooLarge, "capture image exceeds max_bytes");
        Vector<u8> bytes;
        if (!ReadPng(frame._image_path, max_bytes, bytes, error))
            return AutomationResult::Fail(bytes.empty() ? AutomationErrors::kCommandFailed : AutomationErrors::kArtifactTooLarge, std::move(error));
        AutomationObject manifest{{"capture_id", AutomationValue(id)},
                                  {"session_id", AutomationValue(job._preview_id)},
                                  {"frame_index", AutomationValue(static_cast<u64>(frame_index))},
                                  {"asset_guid", AutomationValue(frame._diagnostics.at("asset_guid").AsString())},
                                  {"asset_revision", AutomationValue(frame._asset_revision)},
                                  {"snapshot_revision", AutomationValue(frame._snapshot_revision)},
                                  {"seed", AutomationValue(frame._seed)},
                                  {"seed_source", AutomationValue(frame._seed_override ? "override" : "asset")},
                                  {"fixed_step", AutomationValue(frame._fixed_step)},
                                  {"emitter_velocity", Vector3Value(frame._emitter_velocity)},
                                  {"motion_clock", AutomationValue("simulation_time")},
                                  {"playback_speed", AutomationValue(frame._playback_speed)},
                                  {"requested_time", AutomationValue(frame._requested_time)},
                                  {"actual_time", AutomationValue(frame._actual_time)},
                                  {"tick", AutomationValue(frame._tick)},
                                  {"tick_scope", AutomationValue(job._gpu_current_capture ? "owner_timeline_at_capture" : "cpu_simulation")},
                                  {"render_frame", AutomationValue(frame._render_frame)},
                                  {"width", AutomationValue(frame._width)},
                                  {"height", AutomationValue(frame._height)},
                                  {"background", AutomationValue(frame._background)},
                                  {"exposure_ev", AutomationValue(frame._exposure_ev)},
                                  {"anti_aliasing", AutomationValue(frame._anti_aliasing == Render::EAntiAliasing::kTAA ? "taa" : "none")},
                                  {"capture_stage", AutomationValue("final_postprocess_output")},
                                  {"camera_mode", AutomationValue(frame._camera_auto_fit ? "auto_fit" : "fixed")},
                                  {"camera_position", Vector3Value(frame._camera_position)},
                                  {"camera_target", Vector3Value(frame._camera_target)},
                                  {"camera_fov", AutomationValue(frame._camera_fov)},
                                  {"ground", AutomationValue(frame._ground)},
                                  {"emitter_position", Vector3Value(frame._emitter_position)},
                                  {"emitter_rotation_radians", Vector3Value(frame._emitter_rotation_radians)},
                                  {"isolate_emitter_ids", AutomationValue(EmitterIdValues(frame._isolate_emitter_ids))},
                                  {"diagnostics", AutomationValue(frame._diagnostics)},
                                  {"render_diagnostics", AutomationValue(frame._render_diagnostics)}};
        AutomationObject response = std::move(manifest);
        response.emplace("mime_type", AutomationValue("image/png"));
        response.emplace("image_bytes", AutomationValue(static_cast<u64>(bytes.size())));
        response.emplace("image_base64", AutomationValue(EncodeBase64(bytes)));
        return AutomationResult::Ok(AutomationValue(std::move(response)));
    }

    AutomationResult AutomationVfxPreviewService::HandleCaptureCancel(const AutomationObject &arguments)
    {
        String error;
        if (!HasOnlyFields(arguments, {"capture_id"}, error))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
        if (!Application::IsMainThread())
            return AutomationResult::Fail("main_thread_required", "VFX capture cancellation must run on the Editor main thread");
        const auto id_it = arguments.find("capture_id");
        if (id_it == arguments.end() || !id_it->second.IsInt())
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "capture_id is required");
        auto found = _state->_captures.find(id_it->second.AsUInt());
        if (found == _state->_captures.end())
            return AutomationResult::Fail(AutomationErrors::kCaptureNotFound, "VFX capture_id is unknown or expired");
        if (found->second._state == CaptureState::kSeeking || found->second._state == CaptureState::kCapturing)
            FailCapture(found->second, AutomationErrors::kCancelled, "capture cancelled by caller", true);
        return AutomationResult::Ok(BuildCaptureStatus(found->second));
    }

    AutomationResult AutomationVfxPreviewService::HandleSample(const AutomationObject &arguments) const
    {
        String error;
        if (!HasOnlyFields(arguments, {"session_id", "emitter_id", "max_samples", "attributes", "instance_serial"}, error))
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::move(error));
        if (!Application::IsMainThread())
            return AutomationResult::Fail("main_thread_required", "VFX particle sampling must run on the Editor main thread");
        const u64 session_id = arguments.at("session_id").AsUInt();
        const auto found = _state->_sessions.find(session_id);
        if (found == _state->_sessions.end())
            return AutomationResult::Fail("preview_session_not_found", "preview session_id is unknown or closed");
        RefreshSessionRevision(found->second);
        const u64 max_samples = arguments.contains("max_samples") ? arguments.at("max_samples").AsUInt() : 32u;
        if (max_samples == 0u || max_samples > kMaxParticleSamples)
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "max_samples must be in [1,256]");
        Guid emitter_id = Guid::EmptyGuid();
        if (const auto emitter = arguments.find("emitter_id"); emitter != arguments.end())
        {
            if (!emitter->second.IsString())
                return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "emitter_id must be a GUID");
            emitter_id = Guid(emitter->second.AsString());
            if (!emitter_id.IsValid() || emitter_id.IsEmpty())
                return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "emitter_id must be a nonempty GUID");
        }
        u64 instance_serial = 0u;
        if (const auto serial = arguments.find("instance_serial"); serial != arguments.end())
        {
            if (!serial->second.IsInt() || (std::holds_alternative<i64>(serial->second.StorageRef()) && serial->second.AsInt() < 0))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "instance_serial must be a nonnegative integer");
            instance_serial = serial->second.AsUInt();
        }
        Vector<VfxParticleSample> samples;
        if (!found->second._preview->CopySamples(emitter_id, static_cast<u32>(max_samples), samples, error, instance_serial))
            return AutomationResult::Fail("sample_unavailable", std::move(error));
        Vector<String> requested_attributes{"position", "velocity", "size", "color", "age", "lifetime", "rotation"};
        if (const auto attributes = arguments.find("attributes"); attributes != arguments.end())
        {
            requested_attributes.clear();
            for (const AutomationValue &attribute : attributes->second.AsArray())
            {
                if (!attribute.IsString())
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "attributes must be strings");
                requested_attributes.push_back(attribute.AsString());
            }
        }
        AutomationArray output;
        for (const VfxParticleSample &sample : samples)
        {
            AutomationObject item{{"emitter_id", AutomationValue(sample._emitter_id.ToString())}, {"stable_id", AutomationValue(sample._stable_id)}};
            for (const String &attribute : requested_attributes)
            {
                if (attribute == "position")
                    item.emplace(attribute, AutomationValue(AutomationArray{AutomationValue(sample._position.x), AutomationValue(sample._position.y),
                                                                            AutomationValue(sample._position.z)}));
                else if (attribute == "velocity")
                    item.emplace(attribute, AutomationValue(AutomationArray{AutomationValue(sample._velocity.x), AutomationValue(sample._velocity.y),
                                                                            AutomationValue(sample._velocity.z)}));
                else if (attribute == "size")
                    item.emplace(attribute, AutomationValue(AutomationArray{AutomationValue(sample._size.x), AutomationValue(sample._size.y)}));
                else if (attribute == "color")
                    item.emplace(attribute, AutomationValue(AutomationArray{AutomationValue(sample._color.x), AutomationValue(sample._color.y),
                                                                            AutomationValue(sample._color.z), AutomationValue(sample._color.w)}));
                else if (attribute == "age")
                    item.emplace(attribute, AutomationValue(sample._age));
                else if (attribute == "lifetime")
                    item.emplace(attribute, AutomationValue(sample._lifetime));
                else if (attribute == "rotation")
                    item.emplace(attribute, AutomationValue(sample._rotation));
                else
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unsupported sample attribute: " + attribute);
            }
            output.emplace_back(std::move(item));
        }
        const VfxPreviewStatus status = found->second._preview->GetStatus();
        return AutomationResult::Ok(AutomationValue(AutomationObject{{"source", AutomationValue("cpu")},
                                                                     {"available", AutomationValue(true)},
                                                                     {"coordinate_space", AutomationValue("world")},
                                                                     {"instance_serial", AutomationValue(instance_serial)},
                                                                     {"composition_serial", AutomationValue(instance_serial)},
                                                                     {"stale", AutomationValue(status._stale)},
                                                                     {"preview_generation", AutomationValue(status._generation)},
                                                                     {"asset_guid", AutomationValue(status._asset_guid.ToString())},
                                                                     {"snapshot_revision", AutomationValue(status._snapshot_revision)},
                                                                     {"pinned_assets", VfxPinnedAssetsValue(found->second._preview->GetPinnedAssets())},
                                                                     {"tick", AutomationValue(status._tick)},
                                                                     {"asset_revision", AutomationValue(status._asset_revision)},
                                                                     {"samples", AutomationValue(std::move(output))}}));
    }

    void AutomationVfxPreviewService::BeginFrameCapture(CaptureJob &job, const VfxPreviewStatus &status)
    {
        if (Render::RenderPipeline::Instance() == nullptr)
        {
            FailCapture(job, "render_pipeline_unavailable", "RenderPipeline is not initialized", false);
            return;
        }
        CaptureJob::CapturedFrame &captured = job._pending_frame;
        captured._requested_time = job._requested_times[job._frame_index];
        captured._actual_time = status._actual_time;
        captured._tick = status._tick;
        captured._asset_revision = status._asset_revision;
        captured._snapshot_revision = status._snapshot_revision;
        captured._diagnostics = DiagnosticsObject(status._runtime);
        captured._diagnostics.emplace("pinned_assets", VfxPinnedAssetsValue(job._preview->GetPinnedAssets()));
        const VfxPreviewSettings &settings = job._preview->GetSettings();
        captured._seed = job._preview->GetEffectiveSeed();
        captured._seed_override = settings._use_seed_override;
        captured._fixed_step = settings._fixed_step;
        captured._playback_speed = settings._playback_speed;
        captured._background = settings._background_name;
        captured._exposure_ev = settings._exposure_ev;
        captured._width = settings._width;
        captured._height = settings._height;
        captured._anti_aliasing = settings._anti_aliasing;
        captured._camera_auto_fit = settings._camera_auto_fit;
        captured._ground = settings._ground;
        captured._camera_fov = settings._camera_fov;
        captured._camera_position = job._preview->GetActualCameraPosition();
        captured._camera_target = job._preview->GetActualCameraTarget();
        captured._emitter_position = settings._emitter_position;
        captured._emitter_velocity = settings._emitter_velocity;
        captured._emitter_rotation_radians = settings._emitter_rotation_radians;
        captured._isolate_emitter_ids = settings._isolate_emitter_ids;
        job._has_pending_frame = true;
        Render::ImageCaptureSequenceDesc capture;
        capture._output_format = Render::EImageCaptureOutputFormat::kPng;
        capture._frame_count = 1u;
        capture._frame_interval = 1u;
        capture._tone_map_hdr = false;
        capture._file_prefix = "capture";
        capture._write_manifest = true;
        const std::filesystem::path sample_directory = job._output_directory / std::format("sample_{:02}", job._frame_index);
        if (!IsPathWithinCapture(job._project_root, job._output_directory, sample_directory, job._id))
        {
            FailCapture(job, AutomationErrors::kPathNotAllowed, "VFX sample path escaped its generated artifact directory", false);
            return;
        }
        capture._output_directory = sample_directory.wstring();
        job._image_session_id = Render::ImageCaptureService::BeginSequence(capture);
        if (job._image_session_id == 0u)
        {
            FailCapture(job, "capture_start_failed", "ImageCaptureService rejected the VFX PNG capture", false);
            return;
        }
        {
            std::lock_guard lock(job._render_diagnostics->_mutex);
            job._render_diagnostics->_diagnostics = {};
            job._render_diagnostics->_available = false;
        }
        job._capture_result->store(0u, std::memory_order_release);
        job._render_submitted = false;
        SubmitFrameRender(job);
    }

    void AutomationVfxPreviewService::SubmitFrameRender(CaptureJob &job)
    {
        if (Render::RenderPipeline::Instance() == nullptr)
        {
            FailCapture(job, "render_pipeline_unavailable", "RenderPipeline is not initialized", true);
            return;
        }
        const Render::ImageCaptureSessionId image_session_id = job._image_session_id;
        const Ref<VfxPreview> preview = job._preview;
        const Ref<Render::RenderTexture> target = std::dynamic_pointer_cast<Render::RenderTexture>(preview->GetRenderTexture()->SharedFromThis());
        if (target == nullptr)
        {
            FailCapture(job, "preview_target_unavailable", "VFX preview render target has no shared owner", true);
            return;
        }
        const auto capture_result = job._capture_result;
        const auto render_frame = job._render_frame;
        const auto render_diagnostics = job._render_diagnostics;
        const u64 render_sequence = preview->SubmitRender(
            *Render::RenderPipeline::Instance(),
            [image_session_id, target, capture_result, render_frame, render_diagnostics](Render::RDG::RenderGraph &graph, Render::RDG::RGHandle color_handle,
                                                                                         Render::RenderPassContext &context)
            {
                render_frame->store(context._frame._frame_index, std::memory_order_release);
                if (!color_handle.IsValid())
                {
                    capture_result->store(3u, std::memory_order_release);
                    Render::ImageCaptureService::ReportError(image_session_id, "preview final color handle is invalid");
                    return;
                }
                const u64 view_id = context._view._view_id;
                graph.AddPass(
                    "VfxAutomationImageCapture", Render::RDG::PassDesc{Render::RDG::EPassType::kCopy},
                    [color_handle](Render::RDG::RenderGraphBuilder &builder) { builder.Read(color_handle, Render::EResourceUsage::kCopySrc); },
                    [color_handle, image_session_id, view_id, capture_result, target,
                     render_diagnostics](Render::RDG::RenderGraph &render_graph, Render::CommandBuffer *commands, const Render::RenderPassContext &)
                    {
                        auto *pipeline = Render::RenderPipeline::Instance();
                        auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
                        auto *feature = renderer != nullptr ? dynamic_cast<Render::VfxRenderFeature *>(renderer->FindFeature("VfxRenderFeature")) : nullptr;
                        if (feature == nullptr)
                        {
                            capture_result->store(3u, std::memory_order_release);
                            Render::ImageCaptureService::ReportError(image_session_id, "VFX render feature is unavailable");
                            return;
                        }
                        const Render::VfxRenderDiagnostics diagnostics = feature->Diagnostics();
                        if (diagnostics._view_id != view_id)
                        {
                            capture_result->store(1u, std::memory_order_release);
                            return;
                        }
                        {
                            std::lock_guard lock(render_diagnostics->_mutex);
                            render_diagnostics->_diagnostics = diagnostics;
                            render_diagnostics->_available = true;
                        }
                        if (diagnostics._pending_materials != 0u)
                        {
                            capture_result->store(1u, std::memory_order_release);
                            return;
                        }
                        if (diagnostics._invalid_materials != 0u || diagnostics._missing_resources != 0u)
                        {
                            capture_result->store(3u, std::memory_order_release);
                            Render::ImageCaptureService::ReportError(image_session_id,
                                                                     std::format("VFX resources invalid or missing: invalid_materials={}, missing_resources={}",
                                                                                 diagnostics._invalid_materials, diagnostics._missing_resources));
                            return;
                        }
                        Render::Texture *texture = render_graph.Resolve<Render::Texture>(color_handle);
                        if (texture == nullptr)
                        {
                            capture_result->store(3u, std::memory_order_release);
                            Render::ImageCaptureService::ReportError(image_session_id, "preview color resource was not resolved");
                            return;
                        }
                        Render::ImageCaptureTextureDesc texture_desc;
                        texture_desc._debug_name = "VfxAutomationPreview";
                        texture_desc._has_explicit_restore_state = true;
                        texture_desc._restore_state = Render::EResourceState::kAllShaderResource;
                        if (Render::ImageCaptureService::TryCapture(image_session_id, *commands, texture, texture_desc))
                            capture_result->store(2u, std::memory_order_release);
                        else
                        {
                            capture_result->store(3u, std::memory_order_release);
                            Render::ImageCaptureService::ReportError(image_session_id, "ImageCaptureService rejected the ready VFX output");
                        }
                    });
            });
        if (render_sequence == 0u)
        {
            FailCapture(job, "preview_render_rejected", "VfxPreview did not submit an independent RenderGraph view", true);
            return;
        }
        job._state = CaptureState::kCapturing;
        job._request_frame = Application::Get().GetFrameCount();
        job._render_submitted = true;
    }

    void AutomationVfxPreviewService::CancelCapturesForSession(u64 session_id, StringView reason)
    {
        for (auto &[id, job] : _state->_captures)
        {
            (void)id;
            if (job._preview_id == session_id && (job._state == CaptureState::kSeeking || job._state == CaptureState::kCapturing))
                FailCapture(job, AutomationErrors::kCancelled, String(reason), true);
        }
    }

    void AutomationVfxPreviewService::FailCapture(CaptureJob &job, String code, String message, bool cancel_image_capture)
    {
        job._preview->CancelSeek();
        if (job._image_session_id != 0u)
        {
            if (cancel_image_capture)
                Render::ImageCaptureService::Cancel(job._image_session_id);
            Render::ImageCaptureService::ReleaseSession(job._image_session_id);
            job._image_session_id = 0u;
        }
        job._state = code == AutomationErrors::kCancelled ? CaptureState::kCancelled : CaptureState::kFailed;
        job._error_code = std::move(code);
        job._error_message = std::move(message);
        if (job._resume_after_capture && !job._preview->GetStatus()._stale && job._preview->GetStatus()._playback_state == EVfxInstanceState::kPaused)
        {
            String resume_error;
            job._preview->Play(resume_error);
        }
    }

    void AutomationVfxPreviewService::PruneCaptures()
    {
        while (_state->_captures.size() > kMaxRetainedCaptures)
        {
            auto oldest = _state->_captures.end();
            for (auto it = _state->_captures.begin(); it != _state->_captures.end(); ++it)
                if (it->second._state == CaptureState::kCompleted || it->second._state == CaptureState::kFailed ||
                    it->second._state == CaptureState::kCancelled)
                    if (oldest == _state->_captures.end() || it->first < oldest->first)
                        oldest = it;
            if (oldest == _state->_captures.end())
                return;
            std::error_code filesystem_error;
            if (IsOwnedCaptureDirectory(oldest->second._project_root, oldest->second._output_directory, oldest->first))
                std::filesystem::remove_all(oldest->second._output_directory, filesystem_error);
            _state->_captures.erase(oldest);
        }
    }

    AutomationValue AutomationVfxPreviewService::BuildPreviewStatus(const PreviewSession &session) const
    {
        const VfxPreviewStatus status = session._preview->GetStatus();
        return AutomationValue(
            AutomationObject{{"session_id", AutomationValue(session._id)},
                             {"generation", AutomationValue(status._generation)},
                             {"asset_guid", AutomationValue(status._asset_guid.ToString())},
                             {"asset_revision", AutomationValue(status._asset_revision)},
                             {"snapshot_revision", AutomationValue(status._snapshot_revision)},
                             {"state", AutomationValue(PlaybackStateName(status._runtime._state))},
                             {"seek_state", AutomationValue(SeekStateName(status._seek_state))},
                             {"tick", AutomationValue(status._tick)},
                             {"tick_scope", AutomationValue(status._runtime._gpu_backend ? "owner_timeline" : "cpu_simulation")},
                             {"requested_time", AutomationValue(status._requested_time)},
                             {"actual_time", AutomationValue(status._actual_time)},
                             {"fixed_step", AutomationValue(session._settings._fixed_step)},
                             {"emitter_velocity", Vector3Value(session._settings._emitter_velocity)},
                             {"motion_clock", AutomationValue("simulation_time")},
                             {"playback_speed", AutomationValue(status._playback_speed)},
                             {"stale", AutomationValue(status._stale)},
                             {"render_pending", AutomationValue(status._render_pending)},
                             {"render_generation", AutomationValue(status._render_generation)},
                             {"width", AutomationValue(session._settings._width)},
                             {"height", AutomationValue(session._settings._height)},
                             {"background", AutomationValue(session._settings._background_name)},
                             {"exposure_ev", AutomationValue(session._settings._exposure_ev)},
                             {"parameters", VfxParameterValues(status._runtime._parameters)},
                             {"parameter_scope", AutomationValue("ephemeral_instance_step_boundary")},
                             {"pinned_assets", VfxPinnedAssetsValue(session._preview->GetPinnedAssets())},
                             {"trigger_plan_count", AutomationValue(status._trigger_plan_count)},
                             {"trigger_plan_pending", AutomationValue(status._trigger_plan_pending)},
                             {"next_trigger_tick", AutomationValue(status._next_trigger_tick)},
                             {"diagnostics", AutomationValue(DiagnosticsObject(status._runtime))},
                             {"render_diagnostics", RenderDiagnosticsSnapshotValue(session._last_render_diagnostics, session._last_render_tick)},
                             {"error", AutomationValue(status._error)}});
    }

    bool AutomationVfxPreviewService::RefreshSessionRevision(PreviewSession &session) const
    {
        const VfxPreviewStatus pinned = session._preview->GetStatus();
        if (pinned._stale)
            return false;
        const auto handle = AssetSystem::Get().GetHandle<VfxAsset>(pinned._asset_guid);
        const Ref<const VfxAsset> current_asset = handle.Resolve();
        const auto current_metadata = AssetSystem::Get().Database().Find(pinned._asset_guid);
        if (current_asset != nullptr && current_metadata.has_value() && current_metadata->_type == VfxAsset::StaticType() &&
            AssetSystem::Get().Authoring().EditState(current_metadata->_guid)._revision == pinned._asset_revision &&
            handle.GetRevision() == pinned._snapshot_revision && session._preview->ArePinnedAssetsCurrent())
            return false;
        session._preview->MarkStale();
        return true;
    }

    AutomationValue AutomationVfxPreviewService::BuildCaptureStatus(const CaptureJob &job) const
    {
        const bool has_image_session = job._image_session_id != 0u;
        const Render::ImageCaptureStatus image_status =
            has_image_session ? Render::ImageCaptureService::GetStatus(job._image_session_id) : Render::ImageCaptureStatus{};
        const char *state = "seeking";
        switch (job._state)
        {
        case CaptureState::kCapturing:
            state = "capturing";
            break;
        case CaptureState::kCompleted:
            state = "completed";
            break;
        case CaptureState::kFailed:
            state = "failed";
            break;
        case CaptureState::kCancelled:
            state = "cancelled";
            break;
        default:
            break;
        }
        AutomationArray manifest;
        for (const CaptureJob::CapturedFrame &frame : job._frames)
            manifest.emplace_back(
                AutomationObject{{"asset_guid", AutomationValue(frame._diagnostics.at("asset_guid").AsString())},
                                 {"asset_revision", AutomationValue(frame._asset_revision)},
                                 {"snapshot_revision", AutomationValue(frame._snapshot_revision)},
                                 {"seed", AutomationValue(frame._seed)},
                                 {"fixed_step", AutomationValue(frame._fixed_step)},
                                  {"emitter_velocity", Vector3Value(frame._emitter_velocity)},
                                  {"motion_clock", AutomationValue("simulation_time")},
                                 {"playback_speed", AutomationValue(frame._playback_speed)},
                                 {"requested_time", AutomationValue(frame._requested_time)},
                                 {"actual_time", AutomationValue(frame._actual_time)},
                                 {"tick", AutomationValue(frame._tick)},
                                  {"tick_scope", AutomationValue(job._gpu_current_capture ? "owner_timeline_at_capture" : "cpu_simulation")},
                                 {"render_frame", AutomationValue(frame._render_frame)},
                                 {"capture_stage", AutomationValue("final_postprocess_output")},
                                 {"resolution", AutomationValue(AutomationArray{AutomationValue(frame._width), AutomationValue(frame._height)})},
                                 {"diagnostics", AutomationValue(frame._diagnostics)},
                                 {"render_diagnostics", AutomationValue(frame._render_diagnostics)},
                                 {"image_available", AutomationValue(std::filesystem::exists(frame._image_path))}});
        AutomationObject result{
            {"capture_id", AutomationValue(job._id)},
            {"session_id", AutomationValue(job._preview_id)},
            {"state", AutomationValue(state)},
            {"requested_frames", AutomationValue(static_cast<u64>(job._requested_times.size()))},
            {"completed_frames", AutomationValue(static_cast<u64>(job._frames.size()))},
            {"frame_index", AutomationValue(job._frame_index)},
            {"render_submitted", AutomationValue(job._render_submitted)},
            {"render_frame", job._render_submitted ? AutomationValue(job._render_frame->load(std::memory_order_acquire)) : AutomationValue(nullptr)},
            {"readback_submitted", AutomationValue(job._capture_result->load(std::memory_order_acquire) == 2u)},
            {"image_capture_state", AutomationValue(has_image_session ? ImageCaptureStateName(image_status._state) : "unavailable")},
            {"image_in_flight_count", AutomationValue(image_status._in_flight_count)},
            {"image_completed_frames", AutomationValue(image_status._completed_frame_count)},
            {"image_requested_frames", AutomationValue(image_status._requested_frame_count)},
            {"render_diagnostics", RenderDiagnosticsSnapshotValue(job._render_diagnostics, job._pending_frame._tick)},
            {"manifest", AutomationValue(std::move(manifest))}};
        if (!job._error_code.empty())
        {
            result.emplace("error_code", AutomationValue(job._error_code));
            result.emplace("error_message", AutomationValue(job._error_message));
        }
        return AutomationValue(std::move(result));
    }
} // namespace Ailu::Editor
