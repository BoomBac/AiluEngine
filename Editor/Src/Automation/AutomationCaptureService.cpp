#include "Automation/AutomationCaptureService.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/ViewCaptureService.h"
#include "EditorApp.h"

#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Project/ProjectManager.h"
#include "Render/GraphicsContext.h"
#include "Render/GpuResource.h"
#include "Render/ImageCapture/Adapters/RenderGraphImageCaptureBridge.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderingStates.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Features/RayTraceGI.h"
#include "Render/Features/Surfel/SurfelGI.h"
#include "Render/Features/VolumetricFog.h"
#include "Render/LightTransport/SurfelReferenceFill.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

#include <filesystem>
#include <format>
#include <cmath>
#include <limits>
#include <optional>

namespace Ailu
{
    namespace Editor
    {
        using namespace Render;

        namespace
        {
            // 会话信息由 EditorLayer 在开始抓帧时登记，自动化侧只读。
            struct ActiveCaptureSession
            {
                ImageCaptureSessionId _session_id = 0u;
                String _pass_name;
                String _resource_name;
                WString _output_directory;
                u32 _frame_count = 0u;
            };

            ActiveCaptureSession &SessionSlot()
            {
                static ActiveCaptureSession s_session;
                return s_session;
            }

            AutomationValue FeatureOverrideValue(const RenderFeature &feature)
            {
                const auto value = feature.ActiveOverride();
                return value == ERenderFeatureOverride::kDefault ? AutomationValue() : AutomationValue(value == ERenderFeatureOverride::kEnabled);
            }

            String StateToString(EImageCaptureState state)
            {
                switch (state)
                {
                    case EImageCaptureState::kPending: return "pending";
                    case EImageCaptureState::kCapturing: return "capturing";
                    case EImageCaptureState::kFinalizing: return "finalizing";
                    case EImageCaptureState::kCompleted: return "completed";
                    case EImageCaptureState::kCancelled: return "cancelled";
                    case EImageCaptureState::kFailed: return "failed";
                    default: return "unknown";
                }
            }

            String ResolveProjectRoot()
            {
                return ProjectManager::Get().HasOpenedProject()
                           ? ToChar(ProjectManager::Get().CurrentProject().RootDirectory())
                           : String{};
            }

            SurfelGIFeature *FindSurfelGIFeature()
            {
                auto *pipeline = RenderPipeline::Instance();
                auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
                if (renderer == nullptr)
                    return nullptr;
                for (RenderFeature *feature : renderer->GetFeatures())
                    if (feature != nullptr && feature->Name() == "SurfelGI")
                        return static_cast<SurfelGIFeature *>(feature);
                return nullptr;
            }

            AutomationObject BuildSurfelStaticStatus(const SceneManagement::Scene &scene, const SurfelGIFeature &feature,
                                                     String action)
            {
                const SurfelStaticBuildStats &stats = feature.StaticBuildStats();
                const SurfelPlacementConfig &config = feature.StaticPlacementConfig();
                const u64 checksum = feature.StaticGeometryChecksum();
                const u64 frame_index = g_pGfxContext != nullptr ? g_pGfxContext->GetFrameCount() : 0u;
                GPUBuffer *debug_buffer = feature.DebugSource().Buffer();
                AutomationObject surface_counts;
                for (const auto &[surface_id, count] : stats._placement._surface_counts)
                    surface_counts.emplace(std::to_string(surface_id), AutomationValue(static_cast<i64>(count)));

                AutomationObject result;
                result.emplace("action", AutomationValue(std::move(action)));
                result.emplace("scene_name", AutomationValue(scene.Name()));
                result.emplace("scene_guid", AutomationValue(scene.AssetGuid().ToString()));
                result.emplace("frame_index", AutomationValue(static_cast<i64>(frame_index)));
                result.emplace("build_succeeded", AutomationValue(stats._last_build_succeeded));
                result.emplace("has_result", AutomationValue(stats._has_result));
                result.emplace("message", AutomationValue(stats._message));
                result.emplace("build_serial", AutomationValue(std::to_string(stats._build_serial)));
                result.emplace("geometry_checksum", AutomationValue(std::to_string(checksum)));
                result.emplace("point_count", AutomationValue(static_cast<i64>(feature.DebugSource().PointCount())));
                result.emplace("source_instances", AutomationValue(static_cast<i64>(stats._scene._instances)));
                result.emplace("source_submeshes", AutomationValue(static_cast<i64>(stats._scene._submeshes)));
                result.emplace("source_triangles", AutomationValue(static_cast<i64>(stats._scene._source_triangles)));
                result.emplace("invalid_indices", AutomationValue(static_cast<i64>(stats._scene._invalid_indices)));
                result.emplace("non_finite_triangles", AutomationValue(static_cast<i64>(stats._scene._non_finite_triangles)));
                result.emplace("degenerate_triangles", AutomationValue(static_cast<i64>(stats._scene._degenerate_triangles)));
                result.emplace("unsupported_submeshes", AutomationValue(static_cast<i64>(stats._scene._unsupported_submeshes)));
                result.emplace("skipped_instances", AutomationValue(static_cast<i64>(stats._scene._skipped_instances)));
                result.emplace("candidate_count", AutomationValue(static_cast<i64>(stats._candidates._candidate_count)));
                result.emplace("accepted_count", AutomationValue(static_cast<i64>(stats._placement._accepted_count)));
                result.emplace("rejected_count", AutomationValue(static_cast<i64>(stats._placement._rejected_count)));
                result.emplace("max_cell_occupancy", AutomationValue(static_cast<i64>(stats._placement._max_cell_occupancy)));
                result.emplace("surface_counts", AutomationValue(std::move(surface_counts)));
                result.emplace("extraction_ms", AutomationValue(stats._extraction_ms));
                result.emplace("candidate_ms", AutomationValue(stats._candidate_ms));
                result.emplace("placement_ms", AutomationValue(stats._placement._placement_ms));
                result.emplace("total_ms", AutomationValue(stats._total_ms));
                result.emplace("sample_spacing", AutomationValue(config._sample_spacing));
                result.emplace("seed", AutomationValue(static_cast<i64>(config._seed)));
                result.emplace("max_candidate_count", AutomationValue(static_cast<i64>(config._max_candidate_count)));
                result.emplace("max_surfel_count", AutomationValue(static_cast<i64>(config._max_surfel_count)));
                result.emplace("debug_disk_radius", AutomationValue(feature.StaticDebugDiskRadius()));
                result.emplace("buffer_ready", AutomationValue(debug_buffer != nullptr && debug_buffer->IsReady()));
                result.emplace("buffer_capacity", AutomationValue(static_cast<i64>(feature.DebugSource().Capacity())));
                result.emplace("rendered_disk_count", AutomationValue(static_cast<i64>(feature.DebugStats()._rendered_disk_count)));
                const GPUBuffer *runtime_buffer = feature.SurfelBuffer();
                result.emplace("runtime_buffer_ready", AutomationValue(feature.SurfelCount() > 0u));
                result.emplace("runtime_surfel_count", AutomationValue(static_cast<i64>(feature.SurfelCount())));
                result.emplace("runtime_buffer_capacity", AutomationValue(static_cast<i64>(feature.SurfelBufferCapacity())));
                result.emplace("runtime_buffer_stride", AutomationValue(static_cast<i64>(sizeof(Surfel))));
                result.emplace("runtime_buffer_uav", AutomationValue(runtime_buffer != nullptr && runtime_buffer->IsRandomAccess()));
                return result;
            }

            bool ReadSurfelReferenceVector(const AutomationObject &arguments, const char *name, Vector3f &value, String &error)
            {
                const auto it = arguments.find(name);
                if (it == arguments.end())
                    return true;
                if (!it->second.IsArray() || it->second.AsArray().size() != 3u)
                {
                    error = std::format("{} must be a three-component vector", name);
                    return false;
                }
                const auto &array = it->second.AsArray();
                for (const auto &component : array)
                    if (!component.IsNumber() || !std::isfinite(component.AsFloat()) ||
                        std::abs(component.AsFloat()) > std::numeric_limits<f32>::max())
                    {
                        error = std::format("{} components must be finite float values", name);
                        return false;
                    }
                value = Vector3f(static_cast<f32>(array[0].AsFloat()), static_cast<f32>(array[1].AsFloat()),
                                 static_cast<f32>(array[2].AsFloat()));
                return true;
            }

            const char *SurfelReferenceModeName(LightTransport::ESurfelReferenceMode mode)
            {
                switch (mode)
                {
                case LightTransport::ESurfelReferenceMode::kManualConstant: return "manual_constant";
                case LightTransport::ESurfelReferenceMode::kAnalyticGradient: return "analytic_gradient";
                case LightTransport::ESurfelReferenceMode::kCpuReference: return "cpu_reference";
                default: return "invalid";
                }
            }

            AutomationArray SurfelReferenceVectorValue(const Vector3f &value)
            {
                return {AutomationValue(value.x), AutomationValue(value.y), AutomationValue(value.z)};
            }

            AutomationObject BuildSurfelReferenceStatus(const SceneManagement::Scene *scene, const SurfelGIFeature &feature,
                                                        const String &action, const String &export_path = {})
            {
                const auto &stats = feature.ReferenceStats();
                const auto &settings = feature.ReferenceConfig();
                const bool pending = feature.ReferencePending();
                AutomationObject result;
                result.emplace("action", AutomationValue(action));
                const bool result_succeeded = stats._success;
                result.emplace("mode", AutomationValue(SurfelReferenceModeName(result_succeeded ? stats._settings._mode : settings._mode)));
                result.emplace("requested_mode", AutomationValue(SurfelReferenceModeName(settings._mode)));
                result.emplace("applied_mode", AutomationValue(result_succeeded
                    ? SurfelReferenceModeName(stats._settings._mode) : "none"));
                result.emplace("last_succeeded", AutomationValue(feature.ReferenceLastSucceeded()));
                result.emplace("result_succeeded", AutomationValue(result_succeeded));
                result.emplace("pending", AutomationValue(pending));
                result.emplace("request_id", AutomationValue(std::to_string(feature.ReferenceRequestId())));
                result.emplace("completed_samples", AutomationValue(std::to_string(feature.ReferenceCompletedSamples())));
                result.emplace("requested_samples", AutomationValue(std::to_string(feature.ReferenceTotalSamples())));
                result.emplace("operation_state", AutomationValue(pending ? "running" :
                    result_succeeded && feature.ReferenceLastSucceeded() ? "completed" : "idle_or_failed"));
                result.emplace("message", AutomationValue(feature.ReferenceLastMessage()));
                result.emplace("error", AutomationValue(stats._error));
                result.emplace("provenance", AutomationValue(result_succeeded
                    ? stats._settings._mode == LightTransport::ESurfelReferenceMode::kCpuReference ? "cpu_reference" : "manual"
                    : "none"));
                result.emplace("scene_name", AutomationValue(scene != nullptr ? scene->Name() : String{}));
                result.emplace("scene_guid", AutomationValue(scene != nullptr ? scene->AssetGuid().ToString() : String{}));
                result.emplace("scene_revision", AutomationValue(std::to_string(stats._scene_revision)));
                result.emplace("scene_edit_revision", AutomationValue(std::to_string(scene != nullptr ? scene->EditRevision() : 0u)));
                result.emplace("lighting_revision", AutomationValue(std::to_string(stats._scene_revision)));
                result.emplace("lighting_hash", AutomationValue(std::format("{:016x}", feature.ReferenceLightingHash())));
                result.emplace("geometry_hash", AutomationValue(std::format("{:016x}", feature.StaticGeometryChecksum())));
                result.emplace("point_count", AutomationValue(static_cast<i64>(feature.DebugSource().PointCount())));
                result.emplace("point_revision", AutomationValue(std::to_string(feature.DebugSource().PointRevision())));
                result.emplace("input_point_hash", AutomationValue(std::to_string(stats._input_point_hash)));
                result.emplace("output_point_hash", AutomationValue(std::to_string(stats._output_point_hash)));
                result.emplace("total_samples", AutomationValue(std::to_string(stats._total_samples)));
                result.emplace("samples_per_surfel", AutomationValue(static_cast<i64>(settings._samples_per_surfel)));
                result.emplace("seed", AutomationValue(static_cast<i64>(settings._seed)));
                const auto profile = result_succeeded ? stats._settings._profile : settings._profile;
                const String profile_name = profile == LightTransport::ECpuIrradianceProfile::kLambertReference
                    ? "lambert_reference" : "opaque_ggx_single_surface_scatter";
                result.emplace("profile", AutomationValue(profile_name));
                result.emplace("minimum_irradiance", AutomationValue(SurfelReferenceVectorValue(stats._minimum_irradiance)));
                result.emplace("maximum_irradiance", AutomationValue(SurfelReferenceVectorValue(stats._maximum_irradiance)));
                result.emplace("elapsed_milliseconds", AutomationValue(stats._elapsed_milliseconds));
                result.emplace("error_count", AutomationValue(static_cast<i64>(stats._error_count)));
                result.emplace("non_finite_count", AutomationValue(static_cast<i64>(stats._non_finite_count)));
                result.emplace("max_total_samples", AutomationValue(std::to_string(settings._max_total_samples)));
                result.emplace("manual_irradiance", AutomationValue(SurfelReferenceVectorValue(settings._manual_irradiance)));
                result.emplace("gradient_axis", AutomationValue(SurfelReferenceVectorValue(settings._gradient_axis)));
                result.emplace("gradient_scale", AutomationValue(SurfelReferenceVectorValue(settings._gradient_scale)));
                result.emplace("gradient_offset", AutomationValue(SurfelReferenceVectorValue(settings._gradient_offset)));
                result.emplace("constant_environment", AutomationValue(SurfelReferenceVectorValue(settings._constant_environment)));
                result.emplace("environment_enabled", AutomationValue(settings._environment_enabled));
                result.emplace("environment_nee", AutomationValue(settings._environment_nee));
                result.emplace("export_path", AutomationValue(export_path));
                return result;
            }

            AutomationObject BuildStatusObject()
            {
                ActiveCaptureSession &session = SessionSlot();
                AutomationObject result;
                result.emplace("session_id", AutomationValue(static_cast<u64>(session._session_id)));
                result.emplace("pass_name", AutomationValue(session._pass_name));
                result.emplace("resource_name", AutomationValue(session._resource_name));
                result.emplace("requested_frames", AutomationValue(session._frame_count));
                if (session._session_id == 0u)
                {
                    result.emplace("state", AutomationValue(String("idle")));
                    return result;
                }

                const ImageCaptureStatus status = ImageCaptureService::GetStatus(session._session_id);
                result.emplace("state", AutomationValue(StateToString(status._state)));
                result.emplace("completed_frames", AutomationValue(status._completed_frame_count));
                result.emplace("in_flight_frames", AutomationValue(status._in_flight_count));
                result.emplace("error", AutomationValue(status._error));

                const String project_root = ResolveProjectRoot();
                Path directory(session._output_directory);
                if (directory.is_relative() && !project_root.empty())
                    directory = Path(ToWChar(project_root)) / directory;
                String absolute;
                PathUtils::TryPathToUtf8(directory, absolute);
                result.emplace("output_directory", AutomationValue(absolute));

                // 列出已落盘的图片，便于调用方直接读文件。
                AutomationArray files;
                std::error_code ec;
                if (std::filesystem::is_directory(directory, ec))
                {
                    for (const auto &entry : std::filesystem::recursive_directory_iterator(directory, ec))
                    {
                        if (!entry.is_regular_file())
                            continue;
                        const String extension = entry.path().extension().string();
                        if (extension != ".png" && extension != ".dds")
                            continue;
                        String file_path;
                        if (PathUtils::TryPathToUtf8(entry.path(), file_path))
                            files.emplace_back(AutomationValue(std::move(file_path)));
                    }
                }
                result.emplace("files", AutomationValue(std::move(files)));
                return result;
            }
        }// namespace

        void AutomationCaptureService::Register(EditorAutomationRegistry &registry, ViewCaptureService &view_capture)
        {
            {
                AutomationMethodDesc desc;
                desc._name = "render.capture_gpu";
                desc._description = "Request a native GPU capture through the legacy GraphicsContext facade; this does not confirm file completion.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("backend", "pix or renderdoc; the selected capturer must be loaded before device creation.",
                                            EAutomationValueType::kString, true);
                desc._input_schema.AddParam("open_ui", "Open PIX UI after capture (default false). The legacy RenderDoc entry always opens its UI.",
                                            EAutomationValueType::kBool);
                registry.Register("render.capture_gpu", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        const auto backend_it = arguments.find("backend");
                        if (backend_it == arguments.end() || !backend_it->second.IsString())
                            return AutomationResult::Fail(AutomationError::Make(AutomationErrors::kInvalidArgument, "backend must be pix or renderdoc"));
                        const String backend = backend_it->second.AsString();
                        if (backend != "pix" && backend != "renderdoc")
                            return AutomationResult::Fail(AutomationError::Make(AutomationErrors::kInvalidArgument, "backend must be pix or renderdoc"));
                        const auto ui_it = arguments.find("open_ui");
                        if (ui_it != arguments.end() && !ui_it->second.IsBool())
                            return AutomationResult::Fail(AutomationError::Make(AutomationErrors::kInvalidArgument, "open_ui must be boolean"));
                        const bool open_ui = ui_it != arguments.end() && ui_it->second.AsBool();
                        if (g_pGfxContext == nullptr)
                            return AutomationResult::Fail(AutomationError::Make(AutomationErrors::kCommandFailed, "graphics context is unavailable"));
                        if (backend == "pix")
                            GraphicsContext::Get().TakePixCapture(open_ui);
                        else
                            GraphicsContext::Get().TakeRenderDocCapture();
                        return AutomationResult::Ok(AutomationValue(AutomationObject{
                            {"state", AutomationValue("requested")}, {"backend", AutomationValue(backend)},
                            {"open_ui", AutomationValue(backend == "renderdoc" || open_ui)},
                            {"entry", AutomationValue("GraphicsContext legacy facade")}}));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.capture_window";
                desc._description = "Capture the main window after native UI composition, including dock panels.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("output_directory", "Absolute output directory for one PNG capture.",
                                            EAutomationValueType::kString, true);
                registry.Register("render.capture_window", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        const auto directory = arguments.find("output_directory");
                        Path output;
                        if (directory == arguments.end() || !directory->second.IsString() ||
                            !PathUtils::TryPathFromUtf8(directory->second.AsString(), output) || !output.is_absolute())
                            return AutomationResult::Fail(AutomationError::Make(
                                AutomationErrors::kInvalidArgument, "output_directory must be an absolute UTF-8 path"));
                        auto *pipeline = RenderPipeline::Instance();
                        if (pipeline == nullptr || Application::Get().IsOffscreen())
                            return AutomationResult::Fail(AutomationError::Make(
                                AutomationErrors::kCommandFailed, "main window rendering is unavailable"));
                        auto &session = SessionSlot();
                        if (session._session_id != 0u)
                        {
                            ImageCaptureService::Cancel(session._session_id);
                            RenderGraphImageCaptureBridge::RemoveSelector(session._session_id);
                        }
                        ImageCaptureSequenceDesc capture;
                        capture._frame_count = 1u;
                        capture._output_format = EImageCaptureOutputFormat::kPng;
                        capture._output_directory = output.wstring();
                        capture._file_prefix = "window";
                        capture._tone_map_hdr = false;
                        const auto session_id = ImageCaptureService::BeginSequence(capture);
                        if (session_id == 0u)
                            return AutomationResult::Fail(AutomationError::Make(
                                AutomationErrors::kCommandFailed, "window capture could not start"));
                        session = {session_id, "MainWindowUI", "BackBuffer", output.wstring(), 1u};
                        pipeline->RequestWindowCapture(session_id);
                        return AutomationResult::Ok(AutomationValue(BuildStatusObject()));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.capture_view";
                desc._description =
                    "Queue an async capture of the SceneView, GameView main camera, or a specified camera entity. "
                    "Poll render.capture_view_status and use render.capture_view_read for image content.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("view_kind", "scene, game or camera.", EAutomationValueType::kString, false, false);
                desc._input_schema._params.back()._enum_values = {"scene", "game", "camera"};
                desc._input_schema.AddParam("camera_guid", "Camera entity GUID when view_kind is camera.",
                                            EAutomationValueType::kGuid);
                desc._input_schema.AddParam("width", "Output width (8 to 4095); 0 uses the current view size.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("height", "Output height (8 to 4095); 0 uses the current view size.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("format", "png (default); only PNG is supported.", EAutomationValueType::kString);
                desc._input_schema.AddParam("include_ui", "Editor UI composition is not supported by view capture; must be false.",
                                            EAutomationValueType::kBool);
                desc._input_schema.AddParam("run_id", "Optional caller correlation id copied into status.", EAutomationValueType::kString);
                registry.Register("render.capture_view", std::move(desc),
                    [&view_capture](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        ViewCaptureService::RequestOptions options;
                        const auto view_kind = arguments.find("view_kind");
                        if (view_kind != arguments.end() &&
                            (!view_kind->second.IsString() ||
                             !ViewCaptureService::ParseViewKind(view_kind->second.AsString(), options._view_kind)))
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "view_kind must be scene, game or camera");
                        if (const auto camera = arguments.find("camera_guid"); camera != arguments.end())
                            options._camera_guid = camera->second.AsString();
                        if (options._view_kind == ViewCaptureService::EViewKind::kCamera &&
                            options._camera_guid.empty())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "camera_guid is required when view_kind is camera");
                        for (const char *key : {"width", "height"})
                        {
                            const auto it = arguments.find(key);
                            if (it == arguments.end())
                                continue;
                            if (!it->second.IsInt() || it->second.AsInt() < 0 || it->second.AsInt() > 4095)
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              std::format("{} must be 0 to 4095", key));
                            (String(key) == "width" ? options._width : options._height) =
                                static_cast<u32>(it->second.AsInt());
                        }
                        if (const auto format = arguments.find("format"); format != arguments.end() &&
                            format->second.AsString() != "png")
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "format must be png");
                        if (const auto include_ui = arguments.find("include_ui"); include_ui != arguments.end() &&
                            include_ui->second.AsBool())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "include_ui=true is not supported; use render.capture_window");
                        if (const auto run_id = arguments.find("run_id"); run_id != arguments.end())
                            options._run_id = run_id->second.AsString();
                        return view_capture.Request(options);
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.capture_view_status";
                desc._description = "Poll an async view capture by capture_id.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("capture_id", "Capture id returned by render.capture_view.",
                                            EAutomationValueType::kInteger, true);
                registry.Register("render.capture_view_status", std::move(desc),
                    [&view_capture](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        const auto id = arguments.find("capture_id");
                        if (id == arguments.end() || !id->second.IsInt() || id->second.AsInt() <= 0)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "capture_id must be a positive integer");
                        return view_capture.GetStatus(static_cast<u64>(id->second.AsInt()));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.capture_view_read";
                desc._description =
                    "Read a completed view capture. Returns PNG base64 when it fits max_bytes, plus bounded metadata.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("capture_id", "Capture id returned by render.capture_view.",
                                            EAutomationValueType::kInteger, true);
                desc._input_schema.AddParam("max_bytes", "Maximum image bytes to return (default 8 MiB, maximum 8 MiB).",
                                            EAutomationValueType::kInteger);
                registry.Register("render.capture_view_read", std::move(desc),
                    [&view_capture](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        const auto id = arguments.find("capture_id");
                        if (id == arguments.end() || !id->second.IsInt() || id->second.AsInt() <= 0)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "capture_id must be a positive integer");
                        u64 max_bytes = 0u;
                        if (const auto limit = arguments.find("max_bytes"); limit != arguments.end())
                        {
                            if (!limit->second.IsInt() || limit->second.AsInt() < 0)
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              "max_bytes must be non-negative");
                            max_bytes = static_cast<u64>(limit->second.AsInt());
                        }
                        return view_capture.Read(static_cast<u64>(id->second.AsInt()), max_bytes);
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.capture_view_cancel";
                desc._description = "Cancel an active view capture and restore the camera selection.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("capture_id", "Capture id returned by render.capture_view.",
                                            EAutomationValueType::kInteger, true);
                registry.Register("render.capture_view_cancel", std::move(desc),
                    [&view_capture](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        const auto id = arguments.find("capture_id");
                        if (id == arguments.end() || !id->second.IsInt() || id->second.AsInt() <= 0)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "capture_id must be a positive integer");
                        return view_capture.Cancel(static_cast<u64>(id->second.AsInt()));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.gpu_timings";
                desc._description = "Read GPU panel rolling-average pass times in milliseconds; values may lag rendering.";
                desc._permission = EAutomationPermission::kReadOnly;
                registry.Register("render.gpu_timings", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &) -> AutomationResult
                    {
                        AutomationObject timings;
                        for (const auto &[name, time] : Profiler::Get().GetPassGPUTime())
                            timings.emplace(name, AutomationValue(static_cast<double>(time)));
                        return AutomationResult::Ok(AutomationValue(std::move(timings)));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.surfel_cpu_static";
                desc._description =
                    "Build, inspect, or clear the CPU Static Surfel snapshot for the active scene. Build is explicit and one-shot.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("action", "rebuild, status (default), or clear.", EAutomationValueType::kString);
                desc._input_schema.AddParam("sample_spacing", "World-space placement exclusion spacing (>= 1e-6).",
                                            EAutomationValueType::kFloat);
                desc._input_schema.AddParam("seed", "Exact unsigned 32-bit candidate shuffle seed.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("debug_disk_radius", "Positive visualization radius; does not alter placement.",
                                            EAutomationValueType::kFloat);
                registry.Register("render.surfel_cpu_static", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        String action = "status";
                        if (const auto action_it = arguments.find("action"); action_it != arguments.end())
                        {
                            if (!action_it->second.IsString())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "action must be a string");
                            action = action_it->second.AsString();
                        }
                        if (action != "rebuild" && action != "status" && action != "clear")
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "action must be rebuild, status, or clear");

                        std::optional<f32> sample_spacing;
                        if (const auto it = arguments.find("sample_spacing"); it != arguments.end())
                        {
                            if (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()) ||
                                it->second.AsFloat() < 1e-6 ||
                                it->second.AsFloat() > std::numeric_limits<f32>::max())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              "sample_spacing must be finite, representable, and >= 1e-6");
                            sample_spacing = static_cast<f32>(it->second.AsFloat());
                            if (!std::isfinite(*sample_spacing) || *sample_spacing < 1e-6f)
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              "sample_spacing is outside the supported float range");
                        }

                        std::optional<u32> seed;
                        if (const auto it = arguments.find("seed"); it != arguments.end())
                        {
                            if (!it->second.IsInt() || it->second.AsInt() < 0 ||
                                static_cast<u64>(it->second.AsInt()) > std::numeric_limits<u32>::max())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              "seed must be an exact integer in [0, 4294967295]");
                            seed = static_cast<u32>(it->second.AsInt());
                        }

                        std::optional<f32> debug_disk_radius;
                        if (const auto it = arguments.find("debug_disk_radius"); it != arguments.end())
                        {
                            if (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()) ||
                                it->second.AsFloat() <= 0.0 ||
                                it->second.AsFloat() > std::numeric_limits<f32>::max())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              "debug_disk_radius must be finite, representable, and positive");
                            debug_disk_radius = static_cast<f32>(it->second.AsFloat());
                            if (!std::isfinite(*debug_disk_radius) || *debug_disk_radius <= 0.0f)
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              "debug_disk_radius is outside the float range");
                        }

                        auto *pipeline = RenderPipeline::Instance();
                        auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
                        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                        SurfelGIFeature *surfel_feature = FindSurfelGIFeature();
                        if (scene == nullptr)
                            return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "no scene is open");
                        if (renderer == nullptr || surfel_feature == nullptr)
                            return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "SurfelGIFeature unavailable");

                        Application::Get().WaitForPendingRenderFrame();
                        surfel_feature->SynchronizeStaticScene(*scene);
                        auto &config = surfel_feature->StaticPlacementConfig();
                        if (sample_spacing.has_value())
                            config._sample_spacing = *sample_spacing;
                        if (seed.has_value())
                            config._seed = *seed;
                        if (debug_disk_radius.has_value() && !surfel_feature->SetStaticDebugDiskRadius(*debug_disk_radius))
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "debug_disk_radius must be finite and positive");

                        if (action == "clear")
                        {
                            surfel_feature->ClearDebugFixture();
                        }
                        else if (action == "rebuild")
                        {
                            const bool build_succeeded = surfel_feature->RebuildStatic(*scene);
                            bool debug_component_found = false;
                            if (build_succeeded)
                            {
                                auto &registry = scene->GetRegister();
                                u32 component_index = 0u;
                                for (auto &component : registry.View<ECS::SurfelGIComponent>())
                                {
                                    const ECS::Entity entity = registry.GetEntity<ECS::SurfelGIComponent>(component_index++);
                                    if (!scene->IsEntityEnabled(entity) ||
                                        !registry.IsComponentEnabled<ECS::SurfelGIComponent>(entity) || !component._enabled)
                                        continue;
                                    component._debug_draw_surfels = true;
                                    component._debug_show_irradiance = false;
                                    component._debug_lighting_mode = 0u;
                                    debug_component_found = true;
                                    break;
                                }
                            }
                            AutomationObject result = BuildSurfelStaticStatus(*scene, *surfel_feature, action);
                            result.emplace("debug_component_found", AutomationValue(debug_component_found));
                            result.emplace("operation_succeeded", AutomationValue(build_succeeded));
                            return AutomationResult::Ok(AutomationValue(std::move(result)));
                        }

                        return AutomationResult::Ok(AutomationValue(
                            BuildSurfelStaticStatus(*scene, *surfel_feature, action)));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.surfel_reference";
                desc._description = "Inspect, submit asynchronous CPU Surfel reference fill, reset, or export the current point set. Poll status by request_id for completion.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("action", "status (default), fill, reset, or export.", EAutomationValueType::kString)
                    ._enum_values = {"status", "fill", "reset", "export"};
                desc._input_schema.AddParam("mode", "manual_constant, analytic_gradient, or cpu_reference.",
                                            EAutomationValueType::kString)
                    ._enum_values = {"manual_constant", "analytic_gradient", "cpu_reference"};
                desc._input_schema.AddParam("rgb", "Linear RGB value for manual_constant.", EAutomationValueType::kVector);
                desc._input_schema.AddParam("gradient_axis", "World-space gradient axis.", EAutomationValueType::kVector);
                desc._input_schema.AddParam("gradient_scale", "Per-channel scale applied to dot(position, axis).",
                                            EAutomationValueType::kVector);
                desc._input_schema.AddParam("gradient_offset", "Per-channel non-negative gradient offset.",
                                            EAutomationValueType::kVector);
                desc._input_schema.AddParam("samples_per_surfel", "CPU reference sample count per point; total scene work is capped by the reference budget.",
                                            EAutomationValueType::kInteger).SetRange(
                                                1.0, static_cast<f64>(LightTransport::kMaxSurfelReferenceTotalSamples));
                desc._input_schema.AddParam("seed", "Exact uint32 CPU reference seed.", EAutomationValueType::kInteger)
                    .SetRange(0.0, static_cast<f64>(std::numeric_limits<u32>::max()));
                desc._input_schema.AddParam("profile", "lambert_reference or opaque_ggx_single_surface_scatter.",
                                            EAutomationValueType::kString)
                    ._enum_values = {"lambert_reference", "opaque_ggx_single_surface_scatter"};
                desc._input_schema.AddParam("max_distance", "Finite maximum CPU transport ray distance.", EAutomationValueType::kFloat);
                desc._input_schema.AddParam("ray_offset", "Positive geometric-normal ray offset.", EAutomationValueType::kFloat);
                desc._input_schema.AddParam("environment_nee", "Enable CPU environment next-event sampling.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("environment_enabled", "Explicitly enable constant CPU environment radiance.",
                                            EAutomationValueType::kBool);
                desc._input_schema.AddParam("constant_environment", "Explicit linear RGB environment radiance.",
                                            EAutomationValueType::kVector);
                desc._input_schema.AddParam("path", "CSV/JSON export destination; required for export.", EAutomationValueType::kString);
                registry.Register("render.surfel_reference", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                    {
                        const String action = arguments.contains("action") ? arguments.at("action").AsString() : String("status");
                        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                        SurfelGIFeature *feature = FindSurfelGIFeature();
                        if (feature == nullptr)
                            return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "SurfelGIFeature unavailable");

                        if (action == "status")
                        {
                            feature->PollReferenceFill();
                            return AutomationResult::Ok(AutomationValue(BuildSurfelReferenceStatus(scene, *feature, action)));
                        }

                        if (action == "export")
                        {
                            const auto path_it = arguments.find("path");
                            if (path_it == arguments.end() || !path_it->second.IsString() || path_it->second.AsString().empty())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "path is required for export");
                            String error;
                            if (!feature->ExportReference(path_it->second.AsString(), error))
                            {
                                AutomationObject result = BuildSurfelReferenceStatus(scene, *feature, action, path_it->second.AsString());
                                result.emplace("operation_succeeded", AutomationValue(false));
                                result.emplace("error", AutomationValue(error));
                                return AutomationResult::Ok(AutomationValue(std::move(result)));
                            }
                            AutomationObject result = BuildSurfelReferenceStatus(scene, *feature, action, path_it->second.AsString());
                            result.emplace("operation_succeeded", AutomationValue(true));
                            return AutomationResult::Ok(AutomationValue(std::move(result)));
                        }

                        if (action != "fill" && action != "reset")
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "action must be status, fill, reset, or export");

                        if (action == "reset")
                        {
                            Application::Get().WaitForPendingRenderFrame();
                            feature->ResetReference();
                            AutomationObject result = BuildSurfelReferenceStatus(scene, *feature, action);
                            result.emplace("operation_succeeded", AutomationValue(feature->ReferenceLastSucceeded()));
                            return AutomationResult::Ok(AutomationValue(std::move(result)));
                        }
                        if (feature->ReferencePending())
                        {
                            AutomationObject result = BuildSurfelReferenceStatus(scene, *feature, action);
                            result.emplace("operation_accepted", AutomationValue(false));
                            result.emplace("operation_succeeded", AutomationValue(false));
                            result.emplace("error", AutomationValue("A Surfel reference fill is already running"));
                            return AutomationResult::Ok(AutomationValue(std::move(result)));
                        }

                        auto &config = feature->ReferenceConfig();
                        const auto mode_it = arguments.find("mode");
                        if (mode_it != arguments.end())
                        {
                            const String mode = mode_it->second.AsString();
                            if (mode == "manual_constant") config._mode = LightTransport::ESurfelReferenceMode::kManualConstant;
                            else if (mode == "analytic_gradient") config._mode = LightTransport::ESurfelReferenceMode::kAnalyticGradient;
                            else if (mode == "cpu_reference") config._mode = LightTransport::ESurfelReferenceMode::kCpuReference;
                        }
                        String parse_error;
                        if (!ReadSurfelReferenceVector(arguments, "rgb", config._manual_irradiance, parse_error) ||
                            !ReadSurfelReferenceVector(arguments, "gradient_axis", config._gradient_axis, parse_error) ||
                            !ReadSurfelReferenceVector(arguments, "gradient_scale", config._gradient_scale, parse_error) ||
                            !ReadSurfelReferenceVector(arguments, "gradient_offset", config._gradient_offset, parse_error) ||
                            !ReadSurfelReferenceVector(arguments, "constant_environment", config._constant_environment, parse_error))
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, parse_error);

                        if (const auto it = arguments.find("samples_per_surfel"); it != arguments.end())
                        {
                            if (!it->second.IsInt() || it->second.AsInt() < 1 || it->second.AsInt() >
                                    static_cast<i64>(LightTransport::kMaxSurfelReferenceTotalSamples))
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              "samples_per_surfel must be a positive integer within the reference sample budget");
                            config._samples_per_surfel = static_cast<u32>(it->second.AsInt());
                        }
                        if (const auto it = arguments.find("seed"); it != arguments.end())
                        {
                            if (!it->second.IsInt() || it->second.AsInt() < 0 || static_cast<u64>(it->second.AsInt()) >
                                    std::numeric_limits<u32>::max())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              "seed must be in [0, 4294967295]");
                            config._seed = static_cast<u32>(it->second.AsInt());
                        }
                        if (const auto it = arguments.find("profile"); it != arguments.end())
                        {
                            const String profile = it->second.AsString();
                            if (profile == "lambert_reference") config._profile = LightTransport::ECpuIrradianceProfile::kLambertReference;
                            else if (profile == "opaque_ggx_single_surface_scatter")
                                config._profile = LightTransport::ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
                            else return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unsupported CPU reference profile");
                        }
                        auto read_positive_float = [&](const char *name, float &target, bool allow_zero)
                        {
                            const auto it = arguments.find(name);
                            if (it == arguments.end()) return true;
                            if (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()) ||
                                it->second.AsFloat() > std::numeric_limits<float>::max() ||
                                (allow_zero ? it->second.AsFloat() < 0.0 : it->second.AsFloat() <= 0.0))
                            {
                                parse_error = std::format("{} must be finite and {}", name, allow_zero ? "non-negative" : "positive");
                                return false;
                            }
                            target = static_cast<float>(it->second.AsFloat());
                            if (!std::isfinite(target) || (allow_zero ? target < 0.0f : target <= 0.0f))
                            {
                                parse_error = std::format("{} is outside the supported float range", name);
                                return false;
                            }
                            return true;
                        };
                        if (!read_positive_float("max_distance", config._max_distance, false) ||
                            !read_positive_float("ray_offset", config._ray_offset, false))
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, parse_error);
                        if (const auto it = arguments.find("environment_nee"); it != arguments.end())
                        {
                            if (!it->second.IsBool())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "environment_nee must be boolean");
                            config._environment_nee = it->second.AsBool();
                        }
                        if (const auto it = arguments.find("environment_enabled"); it != arguments.end())
                        {
                            if (!it->second.IsBool())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "environment_enabled must be boolean");
                            config._environment_enabled = it->second.AsBool();
                        }
                        if (config._mode == LightTransport::ESurfelReferenceMode::kCpuReference &&
                            config._environment_enabled && !arguments.contains("constant_environment"))
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "constant_environment must be explicit when environment_enabled is true");

                        if (scene != nullptr)
                        {
                            Application::Get().WaitForPendingRenderFrame();
                            feature->SynchronizeStaticScene(*scene);
                        }
                        if (feature->DebugSource().PointCount() == 0u)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "No Surfel points; call render.surfel_cpu_static rebuild or load a debug fixture first");
                        const u64 geometry_hash = feature->StaticGeometryChecksum();
                        const u32 point_count = feature->DebugSource().PointCount();
                        const u64 point_revision = feature->DebugSource().PointRevision();
                        const bool cpu_reference = config._mode == LightTransport::ESurfelReferenceMode::kCpuReference;
                        String error;
                        auto progress = EditorApp::GetEditor()->GetProgressService().BeginTask("Surfel reference fill", 0u, false);
                        if (!progress.Id())
                            return AutomationResult::Fail(AutomationErrors::kEditorNotReady,
                                                          "Editor progress service is shutting down");
                        const bool accepted = feature->FillReference(cpu_reference ? scene : nullptr, error,
                            [progress](u64, bool succeeded, const String &message) mutable
                            {
                                if (succeeded)
                                {
                                    progress.SetMessage("Surfel reference fill completed");
                                    progress.Complete();
                                }
                                else if (message.find("Reference fill cancelled") != String::npos)
                                {
                                    progress.SetMessage(message);
                                    progress.Cancel();
                                }
                                else
                                {
                                    progress.SetMessage(message);
                                    progress.Fail(message);
                                }
                            },
                            [progress](u64 completed, u64 total) mutable
                            {
                                progress.SetTotal(total);
                                progress.SetCompleted(completed);
                            });
                        const bool geometry_stable = geometry_hash == feature->StaticGeometryChecksum() &&
                                                     point_count == feature->DebugSource().PointCount() &&
                                                     point_revision == feature->DebugSource().PointRevision();
                        if (!accepted || !geometry_stable)
                        {
                            if (!geometry_stable)
                                error = "Reference operation changed the fixed Surfel point set";
                            AutomationObject result = BuildSurfelReferenceStatus(scene, *feature, action);
                            result.emplace("operation_accepted", AutomationValue(false));
                            result.emplace("operation_succeeded", AutomationValue(false));
                            result.emplace("geometry_stable", AutomationValue(geometry_stable));
                            result.emplace("error", AutomationValue(error));
                            progress.Fail(error);
                            return AutomationResult::Ok(AutomationValue(std::move(result)));
                        }

                        progress.SetMessage("Fill accepted; CPU samples are running");
                        AutomationObject result = BuildSurfelReferenceStatus(scene, *feature, action);
                        result.emplace("operation_accepted", AutomationValue(true));
                        result.emplace("operation_succeeded", AutomationValue(!feature->ReferencePending() &&
                                                                               feature->ReferenceLastSucceeded()));
                        result.emplace("pending", AutomationValue(feature->ReferencePending()));
                        result.emplace("request_id", AutomationValue(std::to_string(feature->ReferenceRequestId())));
                        result.emplace("geometry_stable", AutomationValue(true));
                        return AutomationResult::Ok(AutomationValue(std::move(result)));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.surfel_spawn_once";
                desc._description =
                    "Deprecated/removed: legacy Surfel GI placement was removed in M2. "
                    "Use render.surfel_debug_load_fixture (debug-only, produces no GI).";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("capture_pix", "Unused legacy parameter.",
                                            EAutomationValueType::kBool);
                registry.Register("render.surfel_spawn_once", std::move(desc),
                                  [](EditorAutomationContext &, const AutomationObject &) -> AutomationResult
                {
                    return AutomationResult::Fail(AutomationError::Make(
                        "feature_removed",
                        "Surfel GI placement algorithm has been removed; use render.surfel_debug_load_fixture "
                        "(debug-only, produces no GI)."));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.surfel_debug_load_fixture";
                desc._description =
                    "Load, set, or clear isolated Surfel DebugFixture points without DXR (debug-only; produces no GI).";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("action", "load_default (default), clear, or set_points.",
                                            EAutomationValueType::kString);
                desc._input_schema.AddParam("anchor", "Optional [x,y,z] anchor for load_default.",
                                            EAutomationValueType::kVector);
                desc._input_schema.AddParam("points", "Array of fixture point objects for set_points.",
                                            EAutomationValueType::kObject, false, true);
                registry.Register("render.surfel_debug_load_fixture", std::move(desc),
                                  [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                {
                    auto *pipeline = RenderPipeline::Instance();
                    auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
                    SurfelGIFeature *surfel_feature = nullptr;
                    if (renderer != nullptr)
                    {
                        for (auto *feature : renderer->GetFeatures())
                        {
                            if (feature != nullptr && feature->Name() == "SurfelGI")
                            {
                                surfel_feature = static_cast<SurfelGIFeature *>(feature);
                                break;
                            }
                        }
                    }
                    if (surfel_feature == nullptr)
                        return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "SurfelGIFeature unavailable");

                    if (const auto mode_it = arguments.find("mode");
                        mode_it != arguments.end() && mode_it->second.IsString() &&
                        mode_it->second.AsString() != "debug_fixture")
                    {
                        return AutomationResult::Fail(AutomationError::Make(
                            "feature_removed", "Legacy Surfel GI mode has been removed; DebugFixture is the only mode."));
                    }

                    const String action = arguments.contains("action") && arguments.at("action").IsString()
                        ? arguments.at("action").AsString()
                        : String("load_default");

                    if (action == "clear")
                    {
                        surfel_feature->ClearDebugFixture();
                    }
                    else if (action == "load_default")
                    {
                        Vector3f anchor = Vector3f::kZero;
                        if (const auto anchor_it = arguments.find("anchor");
                            anchor_it != arguments.end() && anchor_it->second.IsArray() &&
                            anchor_it->second.AsArray().size() >= 3u)
                        {
                            const auto &a = anchor_it->second.AsArray();
                            anchor = Vector3f(static_cast<f32>(a[0].AsFloat()), static_cast<f32>(a[1].AsFloat()),
                                              static_cast<f32>(a[2].AsFloat()));
                        }
                        surfel_feature->LoadDefaultDebugFixture(anchor);
                    }
                    else if (action == "set_points")
                    {
                        const auto pts_it = arguments.find("points");
                        if (pts_it == arguments.end() || !pts_it->second.IsArray())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "points array is required for set_points");
                        Vector<SurfelDebugData> points;
                        const u32 current_frame = g_pGfxContext != nullptr
                            ? static_cast<u32>(g_pGfxContext->GetFrameCount())
                            : 0u;
                        for (const auto &item : pts_it->second.AsArray())
                        {
                            if (!item.IsObject())
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                              "each point must be an object");
                            const auto &obj = item.AsObject();
                            SurfelDebugData pt{};
                            pt._last_update_frame = current_frame;
                            if (const auto it = obj.find("position"); it != obj.end() && it->second.IsArray() &&
                                it->second.AsArray().size() >= 3u)
                            {
                                const auto &v = it->second.AsArray();
                                pt._position = Vector3f(static_cast<f32>(v[0].AsFloat()), static_cast<f32>(v[1].AsFloat()),
                                                        static_cast<f32>(v[2].AsFloat()));
                            }
                            if (const auto it = obj.find("normal"); it != obj.end() && it->second.IsArray() &&
                                it->second.AsArray().size() >= 3u)
                            {
                                const auto &v = it->second.AsArray();
                                pt._normal = Vector3f(static_cast<f32>(v[0].AsFloat()), static_cast<f32>(v[1].AsFloat()),
                                                      static_cast<f32>(v[2].AsFloat()));
                            }
                            if (const auto it = obj.find("irradiance"); it != obj.end() && it->second.IsArray() &&
                                it->second.AsArray().size() >= 3u)
                            {
                                const auto &v = it->second.AsArray();
                                pt._irradiance = Vector3f(static_cast<f32>(v[0].AsFloat()), static_cast<f32>(v[1].AsFloat()),
                                                          static_cast<f32>(v[2].AsFloat()));
                            }
                            if (const auto it = obj.find("radius"); it != obj.end() && it->second.IsNumber())
                                pt._radius = static_cast<f32>(it->second.AsFloat());
                            if (const auto it = obj.find("cascade_level"); it != obj.end() && it->second.IsInt())
                                pt._cascade_level = static_cast<u32>(std::max<i64>(0, it->second.AsInt()));
                            if (const auto it = obj.find("sample_count"); it != obj.end() && it->second.IsInt())
                                pt._sample_count = static_cast<u32>(std::max<i64>(0, it->second.AsInt()));
                            if (const auto it = obj.find("last_update_frame"); it != obj.end() && it->second.IsInt())
                                pt._last_update_frame = static_cast<u32>(std::max<i64>(0, it->second.AsInt()));
                            if (const auto it = obj.find("age"); it != obj.end() && it->second.IsInt())
                            {
                                const u32 age = static_cast<u32>(std::max<i64>(0, it->second.AsInt()));
                                pt._last_update_frame = current_frame - age;
                            }
                            if (const auto it = obj.find("flags"); it != obj.end() && it->second.IsInt())
                                pt._flags = static_cast<u32>(std::max<i64>(0, it->second.AsInt()));
                            points.push_back(pt);
                        }
                        // Switching back to a fixture invalidates CPU Static snapshot ownership and checksums.
                        surfel_feature->ClearDebugFixture();
                        surfel_feature->DebugSource().SetPoints(points);
                    }
                    else
                    {
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      "action must be load_default, clear, or set_points");
                    }

                    const u32 cap = surfel_feature->DebugSource().Capacity();
                    return AutomationResult::Ok(AutomationValue(AutomationObject{
                        {"mode", AutomationValue("debug_fixture")},
                        {"gi_implemented", AutomationValue(false)},
                        {"point_count", AutomationValue(static_cast<i64>(surfel_feature->DebugSource().PointCount()))},
                        {"buffer_capacity", AutomationValue(static_cast<i64>(cap))},
                        {"buffer_bytes", AutomationValue(static_cast<i64>(cap * sizeof(SurfelDebugData)))},
                        {"max_debug_surfels", AutomationValue(static_cast<i64>(SurfelDebugSource::kMaxDebugSurfels))}}));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.surfel_debug_clear_fixture";
                desc._description = "Clear all isolated Surfel DebugFixture points (debug-only; produces no GI).";
                desc._permission = EAutomationPermission::kExternalEffect;
                registry.Register("render.surfel_debug_clear_fixture", std::move(desc),
                                  [](EditorAutomationContext &, const AutomationObject &) -> AutomationResult
                {
                    auto *pipeline = RenderPipeline::Instance();
                    auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
                    SurfelGIFeature *surfel_feature = nullptr;
                    if (renderer != nullptr)
                    {
                        for (auto *feature : renderer->GetFeatures())
                        {
                            if (feature != nullptr && feature->Name() == "SurfelGI")
                            {
                                surfel_feature = static_cast<SurfelGIFeature *>(feature);
                                break;
                            }
                        }
                    }
                    if (surfel_feature == nullptr)
                        return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "SurfelGIFeature unavailable");

                    surfel_feature->ClearDebugFixture();
                    return AutomationResult::Ok(AutomationValue(AutomationObject{
                        {"mode", AutomationValue("debug_fixture")},
                        {"gi_implemented", AutomationValue(false)},
                        {"point_count", AutomationValue(static_cast<i64>(0))},
                        {"buffer_capacity", AutomationValue(static_cast<i64>(0))},
                        {"buffer_bytes", AutomationValue(static_cast<i64>(0))}}));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.surfel_debug_settings";
                desc._description = "Read or modify active SurfelGIComponent debug flags at runtime (debug-only; produces no GI).";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("enabled", "Component _enabled.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("lighting_enabled", "Legacy component _lighting_enabled (no effect).", EAutomationValueType::kBool);
                desc._input_schema.AddParam("debug_draw_surfels", "Draw debug disks.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("debug_opaque_disks", "Opaque debug disks.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("debug_show_irradiance", "Show irradiance in cascade mode.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("debug_irradiance_exposure", "Exposure multiplier.", EAutomationValueType::kFloat);
                desc._input_schema.AddParam("debug_lighting_mode", "0 cascade, 1 irradiance, 2 sample count, 3 age.", EAutomationValueType::kInteger);
                desc._input_schema.AddParam("debug_coverage", "Show coverage heatmap.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("debug_draw_tile_grid", "Show 16px screen tile grid.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("debug_cascade", "Cascade filter (-1 all, 0..4 specific).", EAutomationValueType::kInteger);
                registry.Register("render.surfel_debug_settings", std::move(desc),
                                  [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                {
                    auto *pipeline = RenderPipeline::Instance();
                    auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
                    SurfelGIFeature *surfel_feature = nullptr;
                    if (renderer != nullptr)
                    {
                        for (auto *feature : renderer->GetFeatures())
                        {
                            if (feature != nullptr && feature->Name() == "SurfelGI")
                            {
                                surfel_feature = static_cast<SurfelGIFeature *>(feature);
                                break;
                            }
                        }
                    }
                    if (const auto mode_it = arguments.find("mode");
                        mode_it != arguments.end() && mode_it->second.IsString() &&
                        mode_it->second.AsString() != "debug_fixture")
                    {
                        return AutomationResult::Fail(AutomationError::Make(
                            "feature_removed", "Legacy Surfel GI mode has been removed; DebugFixture is the only mode."));
                    }

                    auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                    if (scene == nullptr)
                        return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "no scene is open");
                    auto &reg = scene->GetRegister();
                    for (auto &component : reg.View<ECS::SurfelGIComponent>())
                    {
                        if (const auto it = arguments.find("enabled"); it != arguments.end() && it->second.IsBool())
                            component._enabled = it->second.AsBool();
                        if (const auto it = arguments.find("lighting_enabled"); it != arguments.end() && it->second.IsBool())
                            component._lighting_enabled = it->second.AsBool();
                        if (const auto it = arguments.find("debug_draw_surfels"); it != arguments.end() && it->second.IsBool())
                            component._debug_draw_surfels = it->second.AsBool();
                        if (const auto it = arguments.find("debug_opaque_disks"); it != arguments.end() && it->second.IsBool())
                            component._debug_opaque_disks = it->second.AsBool();
                        if (const auto it = arguments.find("debug_show_irradiance"); it != arguments.end() && it->second.IsBool())
                            component._debug_show_irradiance = it->second.AsBool();
                        if (const auto it = arguments.find("debug_irradiance_exposure"); it != arguments.end() && it->second.IsNumber())
                            component._debug_irradiance_exposure = std::clamp(static_cast<f32>(it->second.AsFloat()), 0.0f, 100.0f);
                        if (const auto it = arguments.find("debug_lighting_mode"); it != arguments.end() && it->second.IsInt())
                            component._debug_lighting_mode = static_cast<u32>(std::clamp<i64>(it->second.AsInt(), 0, 3));
                        if (const auto it = arguments.find("debug_coverage"); it != arguments.end() && it->second.IsBool())
                            component._debug_coverage = it->second.AsBool();
                        if (const auto it = arguments.find("debug_draw_tile_grid"); it != arguments.end() && it->second.IsBool())
                            component._debug_draw_tile_grid = it->second.AsBool();
                        if (const auto it = arguments.find("debug_cascade"); it != arguments.end() && it->second.IsInt())
                            component._debug_cascade = static_cast<i32>(std::clamp<i64>(it->second.AsInt(), -1, 4));

                        return AutomationResult::Ok(AutomationValue(AutomationObject{
                            {"mode", AutomationValue("debug_fixture")},
                            {"gi_implemented", AutomationValue(false)},
                            {"enabled", AutomationValue(component._enabled)},
                            {"lighting_enabled", AutomationValue(component._lighting_enabled)},
                            {"debug_draw_surfels", AutomationValue(component._debug_draw_surfels)},
                            {"debug_opaque_disks", AutomationValue(component._debug_opaque_disks)},
                            {"debug_show_irradiance", AutomationValue(component._debug_show_irradiance)},
                            {"debug_irradiance_exposure", AutomationValue(component._debug_irradiance_exposure)},
                            {"debug_lighting_mode", AutomationValue(static_cast<i64>(component._debug_lighting_mode))},
                            {"debug_coverage", AutomationValue(component._debug_coverage)},
                            {"debug_draw_tile_grid", AutomationValue(component._debug_draw_tile_grid)},
                            {"debug_cascade", AutomationValue(static_cast<i64>(component._debug_cascade))},
                            {"fixture_point_count", AutomationValue(static_cast<i64>(
                                surfel_feature != nullptr ? surfel_feature->DebugSource().PointCount() : 0u))},
                            {"fixture_buffer_bytes", AutomationValue(static_cast<i64>(
                                surfel_feature != nullptr
                                    ? surfel_feature->DebugSource().Capacity() * sizeof(SurfelDebugData)
                                    : 0u))}}));
                    }
                    return AutomationResult::Fail(AutomationErrors::kTargetNotFound, "no SurfelGIComponent in scene");
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.capture_pass";
                desc._description =
                    "Capture the output (or input) of a render graph pass for N frames and write it to disk "
                    "as PNG. Returns a session id plus the output directory; poll render.capture_status "
                    "until state is completed.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("pass_name",
                                            "Render graph pass name, e.g. 'RayTrace GI DXR' or 'RayTrace GI'.",
                                            EAutomationValueType::kString, true);
                desc._input_schema.AddParam("resource_name",
                                            "Expected resource name; empty accepts any resource of that pass.",
                                            EAutomationValueType::kString);
                desc._input_schema.AddParam("pass_ordinal",
                                            "Ordinal among passes sharing the same name (0 based).",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("access_index",
                                            "Output (or input) access index of the pass.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("capture_output",
                                            "True captures the pass output, false captures an input.",
                                            EAutomationValueType::kBool);
                desc._input_schema.AddParam("camera_ordinal",
                                            "Camera ordinal when the pipeline runs once per camera.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("frame_count", "Number of frames to capture.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("file_prefix", "Output file prefix.",
                                            EAutomationValueType::kString);
                desc._input_schema.AddParam("output_directory",
                                            "Output directory relative to the project root.",
                                            EAutomationValueType::kString);
                desc._input_schema.AddParam("output_format", "png (default) or dds_native for linear floating-point validation.", EAutomationValueType::kString);
                registry.Register("render.capture_pass", std::move(desc), HandleCapturePass);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.capture_status";
                desc._description = "Query the active capture session state and the files it has written.";
                desc._permission = EAutomationPermission::kReadOnly;
                registry.Register("render.capture_status", std::move(desc), HandleCaptureStatus);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.submission_stats";
                desc._description =
                    "Read the last completed frame's CPU render submission counters (material binding cache, "
                    "material cbuffer frame cache, GPU resource resolve). Used to validate render hot-path work.";
                desc._permission = EAutomationPermission::kReadOnly;
                registry.Register("render.submission_stats", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &) -> AutomationResult
                    {
                        const auto &ds = RenderingStates::DisplayData();
                        const auto gpu_resolve = GpuResourceRegistry::GetResolveStats();
                        const auto registry_sync = GpuResourceRegistry::Get().GetSyncStats();
                        auto counter = [](u64 value) { return AutomationValue(static_cast<double>(value)); };
                        const auto cpu_render_recording_us = counter(static_cast<u64>(ds.CpuRenderRecordingTimeMs * 1000.0f));
                        AutomationObject stats{
                            {"material_capture_count", counter(ds.MaterialCaptureCount)},
                            {"scene_draw_count", counter(ds.SceneDrawCount)},
                            {"scene_draw_adjacent_state_match_count", counter(ds.SceneDrawAdjacentStateMatchCount)},
                            {"material_binding_full_rebuild_count", counter(ds.MaterialBindingResolveCount)},
                            {"material_binding_global_update_count", counter(ds.MaterialBindingGlobalUpdateCount)},
                            {"material_binding_cache_hit_count", counter(ds.MaterialBindingCacheHitCount)},
                            {"material_cbuffer_upload_count", counter(ds.MaterialCBufferUploadCount)},
                            {"material_cbuffer_upload_bytes", counter(ds.MaterialCBufferUploadBytes)},
                            {"material_cbuffer_cache_hit_count", counter(ds.MaterialCBufferCacheHitCount)},
                            {"material_sampler_index_resolve_count", counter(ds.MaterialSamplerIndexResolveCount)},
                            {"material_sampler_index_cache_hit_count", counter(ds.MaterialSamplerIndexCacheHitCount)},
                            {"draw_command_count", counter(ds.DrawCommandCount)},
                            {"frame_rate_fps", AutomationValue(static_cast<double>(ds.FrameRate))},
                            {"draw_sort_item_count", counter(ds.DrawSortItemCount)},
                            {"draw_sort_compare_count", counter(ds.DrawSortCompareCount)},
                            {"draw_batch_compare_count", counter(ds.DrawBatchCompareCount)},
                            {"draw_state_bucket_count", counter(ds.DrawStateBucketCount)},
                            {"draw_batch_count", counter(ds.DrawBatchCount)},
                            {"draw_instanced_batch_count", counter(ds.DrawInstancedBatchCount)},
                            {"draw_instanced_primitive_count", counter(ds.DrawInstancedPrimitiveCount)},
                            {"draw_non_contiguous_batch_count", counter(ds.DrawNonContiguousBatchCount)},
                            {"pipeline_resource_override_count", counter(ds.PipelineResourceOverrideCount)},
                            {"pipeline_resource_submit_count", counter(ds.PipelineResourceSubmitCount)},
                            {"actual_root_slot_bind_count", counter(ds.ActualRootSlotBindCount)},
                            {"skipped_root_slot_bind_count", counter(ds.SkippedRootSlotBindCount)},
                            {"command_group_count", counter(ds.CommandGroupCount)},
                            {"command_list_count", counter(ds.CommandListCount)},
                            {"command_recording_total_ms", AutomationValue(static_cast<double>(ds.CommandRecordingTimeMs))},
                            {"record_batch_count", counter(ds._record_batch_count)},
                            {"record_batch_total_ms", AutomationValue(static_cast<double>(ds._record_batch_time_ms))},
                            {"record_batch_max_ms", AutomationValue(static_cast<double>(ds._record_batch_max_ms))},
                            {"record_batch_queue_total_ms", AutomationValue(static_cast<double>(ds._record_batch_queue_ms))},
                            {"record_batch_queue_max_ms", AutomationValue(static_cast<double>(ds._record_batch_queue_max_ms))},
                            {"record_join_count", counter(ds._record_join_count)},
                            {"record_wait_ms", AutomationValue(static_cast<double>(ds._record_wait_ms))},
                            {"record_wait_help_ms", AutomationValue(static_cast<double>(ds._record_wait_help_ms))},
                            {"record_wait_help_job_count", counter(ds._record_wait_help_job_count)},
                            {"record_wait_yield_count", counter(ds._record_wait_yield_count)},
                            {"gpu_resource_resolve_count", counter(gpu_resolve._total_resolve_count)},
                            {"gpu_resource_resolve_invalid_count", counter(gpu_resolve._invalid_handle_resolve_count)},
                            {"gpu_resource_resolve_locked_count", counter(gpu_resolve._locked_resolve_count)},
                            {"gpu_registry_sync_count", counter(registry_sync._sync_count)},
                            {"gpu_registry_applied_add_count", counter(registry_sync._applied_add_count)},
                            {"gpu_registry_applied_retire_count", counter(registry_sync._applied_retire_count)},
                            {"gpu_registry_collected_resource_count", counter(registry_sync._collected_resource_count)},
                            {"gpu_registry_max_pending_add_count", counter(registry_sync._max_pending_add_count)},
                            {"gpu_registry_max_pending_retire_count", counter(registry_sync._max_pending_retire_count)},
                            // Compatibility: the legacy _ms field has always contained integer microseconds.
                            {"cpu_render_recording_ms", cpu_render_recording_us},
                            {"cpu_render_recording_us", cpu_render_recording_us},
                            {"cpu_render_recording_graph_count", counter(ds.CpuRenderRecordingFrameCount)},
                        };
                        return AutomationResult::Ok(AutomationValue(std::move(stats)));
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.feature_property";
                desc._description = "Read or write an existing reflected feature property at runtime without saving assets.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("name", "Render feature name.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("property_path", "Reflected property name.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("value", "Optional value; omit to read.", EAutomationValueType::kObject);
                registry.Register("render.feature_property", std::move(desc),
                    [](EditorAutomationContext &, const AutomationObject &arguments)
                    {
                        const auto name = arguments.find("name"), path = arguments.find("property_path");
                        if (name == arguments.end() || path == arguments.end() ||
                            !name->second.IsString() || !path->second.IsString())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "name/property_path required");
                        auto *pipeline = RenderPipeline::Instance();
                        auto *renderer = pipeline ? pipeline->GetRenderer() : nullptr;
                        if (!renderer)
                            return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "Renderer unavailable");
                        for (auto *feature : renderer->GetFeatures())
                        {
                            if (!feature || feature->Name() != name->second.AsString()) continue;
                            const auto *type = feature->GetType();
                            const auto *prop = type ? type->FindPropertyByName(path->second.AsString()) : nullptr;
                            if (!prop)
                                return AutomationResult::Fail(AutomationErrors::kPropertyNotFound, "Property unavailable");
                            if (const auto value = arguments.find("value"); value != arguments.end())
                            {
                                if (!prop->IsPublic() || prop->IsConst() || prop->IsStatic() ||
                                    !WriteReflectedProperty(*prop, feature, value->second))
                                    return AutomationResult::Fail(AutomationErrors::kPropertyNotEditable,
                                                                  "Property not editable");
                            }
                            return AutomationResult::Ok(ReadReflectedProperty(*prop, feature));
                        }
                        return AutomationResult::Fail(AutomationErrors::kTargetNotFound, "Feature unavailable");
                    });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.set_feature_active";
                desc._description = "Override a render feature's requested state. The current pipeline and view determine whether it runs.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("name", "Render feature name, e.g. 'RayTraceGI'.",
                                            EAutomationValueType::kString, true);
                desc._input_schema.AddParam("active", "True to activate, false to deactivate.", EAutomationValueType::kBool, false);
                desc._input_schema.AddParam("use_default", "Clear the override and use the pipeline default.", EAutomationValueType::kBool, false);
                registry.Register("render.set_feature_active", std::move(desc), HandleSetFeatureActive);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.list_features";
                desc._description = "List render feature requests and whether each is scheduled for the last resolved view.";
                desc._permission = EAutomationPermission::kReadOnly;
                registry.Register("render.list_features", std::move(desc), HandleListFeatures);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.volumetric_fog_settings";
                desc._description =
                    "Read or change runtime fog quality for validation; dimensions reflect the last rendered frame.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("xy_tile_size", "Pixel tile size, 1 to 32.", EAutomationValueType::kInteger);
                desc._input_schema.AddParam("z_slice_count", "Depth slice count, 16 to 256.", EAutomationValueType::kInteger);
                desc._input_schema.AddParam("temporal", "Enable temporal reprojection.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("density", "Global fog density, 0 to 10.", EAutomationValueType::kFloat);
                desc._input_schema.AddParam("local_lights", "Enable punctual fog lighting.",
                                            EAutomationValueType::kBool);
                desc._input_schema.AddParam("local_light_shadows", "Enable punctual volumetric shadow sampling.",
                                            EAutomationValueType::kBool);
                desc._input_schema.AddParam("local_light_intensity", "Punctual fog gain, 0 to 10.",
                                            EAutomationValueType::kFloat);
                desc._input_schema.AddParam("local_light_supersampling", "Integrate eight samples per punctual froxel.",
                                            EAutomationValueType::kBool);
                desc._input_schema.AddParam("medium_debug_mode", "0 total, 1 global, 2 local, 3 extinction.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("jitter", "Disable only for deterministic reference comparisons.",
                                            EAutomationValueType::kBool);
                desc._input_schema.AddParam("max_local_lights", "Punctual light cap, 0 to 8.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("bounded_local_lights", "Use conservative per-light dispatch bounds.",
                                            EAutomationValueType::kBool);
                desc._input_schema.AddParam("g", "Phase anisotropy, -1 to 1.", EAutomationValueType::kFloat);
                registry.Register("render.volumetric_fog_settings", std::move(desc),
                                  [](EditorAutomationContext &, const AutomationObject &arguments)
                {
                    auto *pipeline = RenderPipeline::Instance();
                    auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
                    VolumetricFog *fog = nullptr;
                    if (renderer != nullptr)
                        for (auto *feature : renderer->GetFeatures())
                            if (feature != nullptr && feature->Name() == "VolumetricFog")
                                fog = dynamic_cast<VolumetricFog *>(feature);
                    if (fog == nullptr)
                        return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "VolumetricFog is unavailable");
                    if (const auto it = arguments.find("jitter"); it != arguments.end() && !it->second.IsBool())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "jitter must be boolean");
                    if (const auto it = arguments.find("local_light_supersampling"); it != arguments.end() &&
                        !it->second.IsBool())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      "local_light_supersampling must be boolean");
                    if (const auto it = arguments.find("local_light_intensity"); it != arguments.end() &&
                        (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()) ||
                         it->second.AsFloat() < 0.0 || it->second.AsFloat() > 10.0))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      "local_light_intensity must be 0 to 10");
                    if (const auto it = arguments.find("bounded_local_lights"); it != arguments.end())
                    {
                        if (!it->second.IsBool())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "bounded_local_lights must be boolean");
                    }
                    for (const char *key : {"xy_tile_size", "z_slice_count"})
                    {
                        const auto it = arguments.find(key);
                        const i64 minimum = String(key) == "xy_tile_size" ? 1 : 16;
                        const i64 maximum = String(key) == "xy_tile_size" ? 32 : 256;
                        if (it != arguments.end() &&
                            (!it->second.IsInt() || it->second.AsInt() < minimum || it->second.AsInt() > maximum))
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          std::format("{} must be {} to {}", key, minimum, maximum));
                    }
                    if (const auto it = arguments.find("temporal"); it != arguments.end() && !it->second.IsBool())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "temporal must be a boolean");
                    if (const auto it = arguments.find("local_light_shadows"); it != arguments.end())
                    {
                        if (!it->second.IsBool())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "local_light_shadows must be boolean");
                    }
                    if (const auto it = arguments.find("local_lights"); it != arguments.end())
                    {
                        if (!it->second.IsBool())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "local_lights must be boolean");
                    }
                    if (const auto it = arguments.find("density"); it != arguments.end())
                    {
                        if (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()) ||
                            it->second.AsFloat() < 0.0 || it->second.AsFloat() > 10.0)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "density must be 0 to 10");
                    }
                    if (const auto it = arguments.find("g"); it != arguments.end())
                    {
                        if (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat()) ||
                            it->second.AsFloat() < -1.0 || it->second.AsFloat() > 1.0)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "g must be -1 to 1");
                    }
                    if (const auto it = arguments.find("medium_debug_mode"); it != arguments.end())
                    {
                        if (!it->second.IsInt() || it->second.AsInt() < 0 || it->second.AsInt() > 3)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "medium_debug_mode must be 0 to 3");
                    }
                    if (const auto it = arguments.find("max_local_lights"); it != arguments.end() &&
                        (!it->second.IsInt() || it->second.AsInt() < 0 || it->second.AsInt() > 8))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "max_local_lights must be 0 to 8");
                    if (const auto it = arguments.find("bounded_local_lights"); it != arguments.end())
                        fog->_bounded_local_lights = it->second.AsBool();
                    if (const auto it = arguments.find("local_light_intensity"); it != arguments.end())
                        fog->_local_light_intensity = static_cast<f32>(it->second.AsFloat());
                    if (const auto it = arguments.find("local_light_supersampling"); it != arguments.end())
                        fog->_local_light_supersampling = it->second.AsBool();
                    if (const auto it = arguments.find("local_light_shadows"); it != arguments.end())
                        fog->_local_light_shadows = it->second.AsBool();
                    if (const auto it = arguments.find("local_lights"); it != arguments.end())
                        fog->_local_lights_enabled = it->second.AsBool();
                    if (const auto it = arguments.find("density"); it != arguments.end())
                        fog->_fog_density = static_cast<f32>(it->second.AsFloat());
                    if (const auto it = arguments.find("g"); it != arguments.end())
                        fog->_g = static_cast<f32>(it->second.AsFloat());
                    if (const auto it = arguments.find("medium_debug_mode"); it != arguments.end())
                        fog->_medium_debug_mode = static_cast<u32>(it->second.AsInt());
                    if (arguments.contains("jitter"))
                        fog->_jitter_enabled = arguments.at("jitter").AsBool();
                    if (arguments.contains("max_local_lights"))
                        fog->_max_local_lights = static_cast<u32>(arguments.at("max_local_lights").AsInt());
                    if (arguments.contains("xy_tile_size"))
                        fog->_xy_tile_size = static_cast<u32>(arguments.at("xy_tile_size").AsInt());
                    if (arguments.contains("z_slice_count"))
                        fog->_z_slice_count = static_cast<u32>(arguments.at("z_slice_count").AsInt());
                    if (arguments.contains("temporal"))
                        fog->_temporal_reprojection = arguments.at("temporal").AsBool();
                    AutomationObject result{
                        {"xy_tile_size", AutomationValue(fog->_xy_tile_size)},
                        {"z_slice_count", AutomationValue(fog->_z_slice_count)},
                        {"temporal", AutomationValue(fog->_temporal_reprojection)},
                        {"density", AutomationValue(fog->_fog_density)},
                        {"g", AutomationValue(fog->_g)},
                        {"medium_debug_mode", AutomationValue(fog->_medium_debug_mode)},
                        {"local_volume_count", AutomationValue(fog->GetLocalFogVolumeCount())},
                        {"jitter", AutomationValue(fog->_jitter_enabled)},
                        {"max_local_lights", AutomationValue(fog->_max_local_lights)},
                        {"local_light_count", AutomationValue(fog->GetLocalLightCount())},
                        {"local_light_froxel_count", AutomationValue(fog->GetLocalLightFroxelCount())},
                        {"bounded_local_lights", AutomationValue(fog->_bounded_local_lights)},
                        {"local_lights", AutomationValue(fog->_local_lights_enabled)},
                        {"local_light_intensity", AutomationValue(fog->_local_light_intensity)},
                        {"local_light_supersampling", AutomationValue(fog->_local_light_supersampling)},
                        {"local_light_shadows", AutomationValue(fog->_local_light_shadows)}};
                    if (const auto *texture = fog->GetAccTexture())
                        result.emplace("accum_dimensions", AutomationValue(AutomationArray{
                            AutomationValue(texture->Width()), AutomationValue(texture->Height()),
                            AutomationValue(texture->Depth())}));
                    if (const auto *texture = fog->GetVolumetricLightTexture())
                        result.emplace("light_dimensions", AutomationValue(AutomationArray{
                            AutomationValue(texture->Width()), AutomationValue(texture->Height()),
                            AutomationValue(texture->Depth())}));
                    return AutomationResult::Ok(AutomationValue(std::move(result)));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.texture_sampling";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._description = "Get or set global manual and SceneView automatic texture mip bias.";
                desc._input_schema.AddParam("manual_bias", "Global material mip bias (-16 to 15.99).", EAutomationValueType::kFloat);
                desc._input_schema.AddParam("auto_bias", "Apply automatic DLSS/FSR bias in SceneView.", EAutomationValueType::kBool);
                registry.Register("render.texture_sampling", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
                {
                    auto *pipeline = RenderPipeline::Instance();
                    auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
                    auto *editor = EditorApp::GetEditor();
                    auto *camera = editor != nullptr ? editor->GetSceneCamera() : nullptr;
                    if (renderer == nullptr || camera == nullptr)
                        return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "Renderer or SceneView camera is unavailable");
                    if (const auto it = arguments.find("manual_bias"); it != arguments.end() &&
                        (!it->second.IsNumber() || !std::isfinite(it->second.AsFloat())))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "manual_bias must be finite");
                    if (const auto it = arguments.find("auto_bias"); it != arguments.end() && !it->second.IsBool())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "auto_bias must be boolean");
                    if (const auto it = arguments.find("manual_bias"); it != arguments.end()) renderer->SetTextureMipBias(static_cast<f32>(it->second.AsFloat()));
                    if (const auto it = arguments.find("auto_bias"); it != arguments.end()) camera->SetAutoTextureMipBiasEnabled(it->second.AsBool());
                    AutomationObject result;
                    result.emplace("manual_bias", AutomationValue(renderer->GetTextureMipBias()));
                    result.emplace("auto_bias", AutomationValue(camera->IsAutoTextureMipBiasEnabled()));
                    result.emplace("automatic_bias", AutomationValue(camera->GetAutoTextureMipBias()));
                    result.emplace("effective_bias", AutomationValue(std::clamp(renderer->GetTextureMipBias() + camera->GetAutoTextureMipBias(), -16.0f, 15.99f)));
                    return AutomationResult::Ok(AutomationValue(std::move(result)));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "render.path_tracer_settings";
                desc._description = "Read or change runtime PathTracer settings and SceneView output size for render validation; does not save the scene.";
                desc._permission = EAutomationPermission::kExternalEffect;
                desc._input_schema.AddParam("enabled", "Enable PathTracer rendering.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("hardware_ray_tracing", "Use DXR instead of Compute.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("temporal", "Enable temporal accumulation.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("accumulation_mode", "disabled, reference or realtime accumulation.",
                                            EAutomationValueType::kString);
                desc._input_schema.AddParam("use_power_weighted_light_sampling", "Use power-weighted Alias light selection; false selects Uniform.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("enable_mnee", "Enable PathTracer MNEE.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("enable_ris", "Enable PathTracer light RIS.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("enable_resampling", "Enable PathTracer reservoir resampling.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("enable_environment_nee", "Use Environment NEE/MIS; false selects the BSDF-only baseline.", EAutomationValueType::kBool);
                desc._input_schema.AddParam("debug_target", "0 final, 1 raw, 2 prev, 3 curr, 4 validity, 5 length.",
                                            EAutomationValueType::kInteger);
                desc._input_schema.AddParam("output_size", "SceneView render dimensions [width,height], each 8 to 4095.", EAutomationValueType::kVector);
                registry.Register("render.path_tracer_settings", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
                {
                    auto *pipeline = RenderPipeline::Instance();
                    auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
                    auto *editor = EditorApp::GetEditor();
                    auto *camera = editor != nullptr ? editor->GetSceneCamera() : nullptr;
                    RayTraceGI *path_tracer = nullptr;
                    if (renderer != nullptr)
                        for (auto *feature : renderer->GetFeatures())
                            if (feature->Name() == "RayTraceGI")
                                path_tracer = dynamic_cast<RayTraceGI *>(feature);
                    if (path_tracer == nullptr || camera == nullptr)
                        return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "PathTracer or SceneView camera is unavailable");
                    for (const char *key : {"enabled", "hardware_ray_tracing", "temporal", "enable_mnee",
                                             "enable_ris", "enable_resampling", "enable_environment_nee"})
                        if (const auto it = arguments.find(key); it != arguments.end() && !it->second.IsBool())
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, std::format("{} must be a boolean", key));
                    if (const auto it = arguments.find("debug_target"); it != arguments.end() &&
                        (!it->second.IsInt() || it->second.AsInt() < 0 || it->second.AsInt() > 5))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "debug_target must be 0 to 5");
                    if (const auto it = arguments.find("accumulation_mode"); it != arguments.end() &&
                        (!it->second.IsString() || (it->second.AsString() != "disabled" &&
                         it->second.AsString() != "reference" && it->second.AsString() != "realtime")))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                      "accumulation_mode must be disabled, reference or realtime");
                    auto output_size = camera->OutputSize();
                    if (const auto it = arguments.find("output_size"); it != arguments.end())
                    {
                        if (!it->second.IsArray() || it->second.AsArray().size() != 2u)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "output_size must be [width,height]");
                        const auto &values = it->second.AsArray();
                        for (const auto &value : values)
                            if (!value.IsInt() || value.AsInt() < 8 || value.AsInt() > 4095)
                                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "output dimensions must be integers from 8 to 4095");
                        output_size = {static_cast<u32>(values[0].AsInt()), static_cast<u32>(values[1].AsInt())};
                    }
                    const bool hardware_supported = GraphicsContext::Get().IsHardwareRayTracingSupported();
                    if (arguments.contains("hardware_ray_tracing") && arguments.at("hardware_ray_tracing").AsBool() && !hardware_supported)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "hardware ray tracing is unsupported");
                    if (arguments.contains("enabled")) renderer->_is_use_raytracing = arguments.at("enabled").AsBool();
                    if (arguments.contains("hardware_ray_tracing")) path_tracer->_use_hardware_ray_tracing = arguments.at("hardware_ray_tracing").AsBool();
                    if (arguments.contains("temporal"))
                        path_tracer->_accumulation_mode = arguments.at("temporal").AsBool()
                            ? Render::EPathTracerAccumulationMode::kRealtime
                            : Render::EPathTracerAccumulationMode::kDisabled;
                    if (arguments.contains("accumulation_mode"))
                    {
                        const auto &mode = arguments.at("accumulation_mode").AsString();
                        path_tracer->_accumulation_mode = mode == "reference"
                            ? Render::EPathTracerAccumulationMode::kReference
                            : mode == "realtime" ? Render::EPathTracerAccumulationMode::kRealtime
                                                  : Render::EPathTracerAccumulationMode::kDisabled;
                    }
                    if (arguments.contains("use_power_weighted_light_sampling"))
                        path_tracer->_use_power_weighted_light_sampling = arguments.at("use_power_weighted_light_sampling").AsBool();
                    if (arguments.contains("enable_mnee"))
                        path_tracer->_enable_mnee = arguments.at("enable_mnee").AsBool();
                    if (arguments.contains("enable_ris")) path_tracer->_enable_ris = arguments.at("enable_ris").AsBool();
                    if (arguments.contains("enable_resampling"))
                        path_tracer->_enable_resampling = arguments.at("enable_resampling").AsBool();
                    if (arguments.contains("enable_environment_nee"))
                        path_tracer->_enable_environment_nee = arguments.at("enable_environment_nee").AsBool();
                    if (arguments.contains("debug_target")) path_tracer->_debug_temporal_target = static_cast<u32>(arguments.at("debug_target").AsInt());
                    if (arguments.contains("output_size")) camera->OutputSize(static_cast<u16>(output_size.x), static_cast<u16>(output_size.y));
                    AutomationObject result;
                    result.emplace("enabled", AutomationValue(renderer->_is_use_raytracing.load()));
                    result.emplace("hardware_ray_tracing", AutomationValue(path_tracer->_use_hardware_ray_tracing));
                    result.emplace("hardware_supported", AutomationValue(hardware_supported));
                    const char *mode_name = "disabled";
                    if (path_tracer->_accumulation_mode == Render::EPathTracerAccumulationMode::kReference)
                        mode_name = "reference";
                    else if (path_tracer->_accumulation_mode == Render::EPathTracerAccumulationMode::kRealtime)
                        mode_name = "realtime";
                    result.emplace("temporal", AutomationValue(
                        path_tracer->_accumulation_mode == Render::EPathTracerAccumulationMode::kRealtime));
                    result.emplace("accumulation_mode", AutomationValue(mode_name));
                    result.emplace("use_power_weighted_light_sampling", AutomationValue(path_tracer->_use_power_weighted_light_sampling));
                    result.emplace("enable_mnee", AutomationValue(path_tracer->_enable_mnee));
                    result.emplace("enable_ris", AutomationValue(path_tracer->_enable_ris));
                    result.emplace("enable_resampling", AutomationValue(path_tracer->_enable_resampling));
                    result.emplace("enable_environment_nee", AutomationValue(path_tracer->_enable_environment_nee));
                    result.emplace("debug_target", AutomationValue(path_tracer->_debug_temporal_target));
                    result.emplace("output_size", AutomationValue(AutomationArray{AutomationValue(output_size.x), AutomationValue(output_size.y)}));
                    return AutomationResult::Ok(AutomationValue(std::move(result)));
                });
            }
        }

        AutomationResult AutomationCaptureService::HandleSetFeatureActive(EditorAutomationContext &,
                                                                          const AutomationObject &arguments)
        {
            const auto name_it = arguments.find("name");
            if (name_it == arguments.end() || !name_it->second.IsString())
            {
                return AutomationResult::Fail(AutomationError::Make(
                    AutomationErrors::kInvalidArgument, "name is required"));
            }
            const auto active_it = arguments.find("active");
            const bool active = active_it == arguments.end() || active_it->second.AsBool(true);
            const auto default_it = arguments.find("use_default");
            const bool use_default = default_it != arguments.end() && default_it->second.AsBool();
            const String target = name_it->second.AsString();

            RenderPipeline *pipeline = RenderPipeline::Instance();
            Renderer *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
            if (renderer == nullptr)
            {
                return AutomationResult::Fail(AutomationError::Make(
                    AutomationErrors::kEditorNotReady, "render pipeline or renderer is not available"));
            }

            if (auto *feature = renderer->FindFeature(target))
            {
                if (use_default)
                    feature->ClearActiveOverride();
                else
                    feature->SetActive(active);
                AutomationObject result;
                result.emplace("name", AutomationValue(target));
                const bool requested = renderer->IsFeatureRequested(*feature);
                const bool scheduled = renderer->IsFeatureScheduled(*feature);
                result.emplace("requested", AutomationValue(requested));
                result.emplace("scheduled", AutomationValue(scheduled));
                result.emplace("active", AutomationValue(requested));
                result.emplace("override", FeatureOverrideValue(*feature));
                return AutomationResult::Ok(AutomationValue(std::move(result)));
            }

            AutomationError error = AutomationError::Make(
                AutomationErrors::kTargetNotFound, std::format("render feature '{}' was not found", target));
            error._details.emplace("name", AutomationValue(target));
            return AutomationResult::Fail(std::move(error));
        }

        AutomationResult AutomationCaptureService::HandleListFeatures(EditorAutomationContext &,
                                                                      const AutomationObject &)
        {
            AutomationArray features;
            RenderPipeline *pipeline = RenderPipeline::Instance();
            Renderer *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
            if (renderer != nullptr)
            {
                for (RenderFeature *feature: renderer->GetFeatures())
                {
                    if (feature == nullptr)
                        continue;
                    AutomationObject entry;
                    entry.emplace("name", AutomationValue(feature->Name()));
                    const bool requested = renderer->IsFeatureRequested(*feature);
                    const bool scheduled = renderer->IsFeatureScheduled(*feature);
                    entry.emplace("requested", AutomationValue(requested));
                    entry.emplace("scheduled", AutomationValue(scheduled));
                    entry.emplace("active", AutomationValue(requested));
                    entry.emplace("override", FeatureOverrideValue(*feature));
                    features.emplace_back(AutomationValue(std::move(entry)));
                }
            }
            AutomationObject result;
            result.emplace("features", AutomationValue(std::move(features)));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        AutomationResult AutomationCaptureService::HandleCapturePass(EditorAutomationContext &,
                                                                     const AutomationObject &arguments)
        {
            const auto arg_string = [&arguments](const char *key, const String &fallback = String{}) -> String
            {
                const auto it = arguments.find(key);
                return it != arguments.end() && it->second.IsString() ? it->second.AsString() : fallback;
            };
            const auto arg_int = [&arguments](const char *key, i64 fallback) -> i64
            {
                const auto it = arguments.find(key);
                return it != arguments.end() && it->second.IsInt() ? it->second.AsInt() : fallback;
            };
            const auto arg_bool = [&arguments](const char *key, bool fallback) -> bool
            {
                const auto it = arguments.find(key);
                return it != arguments.end() && it->second.IsBool() ? it->second.AsBool() : fallback;
            };

            const String pass_name = arg_string("pass_name");
            if (pass_name.empty())
            {
                return AutomationResult::Fail(AutomationError::Make(
                    AutomationErrors::kInvalidArgument, "pass_name is required"));
            }

            const String output_format = arg_string("output_format", "png");
            if (output_format != "png" && output_format != "dds_native")
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument,
                                                          "output_format must be png or dds_native");
            ActiveCaptureSession &session = SessionSlot();
            // 旧会话先收尾，避免选择器残留。
            if (session._session_id != 0u)
            {
                ImageCaptureService::Cancel(session._session_id);
                RenderGraphImageCaptureBridge::RemoveSelector(session._session_id);
                session = {};
            }

            const i64 frame_count = std::max<i64>(1, arg_int("frame_count", 8));
            const String file_prefix = arg_string("file_prefix", "capture");
            const String output_directory = arg_string("output_directory", "Saved/RenderCapture/Automation");

            ImageCaptureSequenceDesc desc;
            desc._frame_count = static_cast<u32>(frame_count);
            desc._frame_interval = 1u;
            desc._output_format = output_format == "dds_native" ? EImageCaptureOutputFormat::kDdsNative : EImageCaptureOutputFormat::kPng;
            desc._file_prefix = file_prefix;
            desc._output_directory = ToWChar(output_directory);
            const ImageCaptureSessionId session_id = ImageCaptureService::BeginSequence(desc);
            if (session_id == 0u)
            {
                return AutomationResult::Fail(AutomationError::Make(
                    AutomationErrors::kCommandFailed, "ImageCaptureService::BeginSequence failed"));
            }

            RenderGraphCaptureSelector selector;
            selector._pass_name = pass_name;
            selector._pass_name_ordinal = static_cast<u32>(std::max<i64>(0, arg_int("pass_ordinal", 0)));
            selector._resource_name = arg_string("resource_name");
            selector._input_access_index = static_cast<u32>(std::max<i64>(0, arg_int("access_index", 0)));
            selector._capture_output = arg_bool("capture_output", true);
            selector._camera_ordinal = static_cast<u32>(std::max<i64>(0, arg_int("camera_ordinal", 0)));
            RenderGraphImageCaptureBridge::SetSelector(session_id, std::move(selector));

            session._session_id = session_id;
            session._pass_name = pass_name;
            session._resource_name = arg_string("resource_name");
            session._frame_count = static_cast<u32>(frame_count);
            {
                const WString root = desc._output_directory.empty() ? L"Saved/RenderCapture" : desc._output_directory;
                session._output_directory = std::filesystem::path(root) / std::format(L"session_{}", session_id);
            }

            LOG_INFO("[Automation] render.capture_pass armed session {} for pass '{}'", session_id, pass_name);
            return AutomationResult::Ok(AutomationValue(BuildStatusObject()));
        }

        AutomationResult AutomationCaptureService::HandleCaptureStatus(EditorAutomationContext &,
                                                                      const AutomationObject &)
        {
            return AutomationResult::Ok(AutomationValue(BuildStatusObject()));
        }
    }// namespace Editor
}// namespace Ailu
