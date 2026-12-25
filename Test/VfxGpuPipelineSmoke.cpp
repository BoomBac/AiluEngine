#include "Render/PostprocessSettings.h"
#include "Render/RenderingData.h"
#include "Framework/Math/Vector.hpp"
#include "Render/GpuResourceRegistry.h"
#include "Scene/EntitySerializer.h"
#include "Assets/AssetEditor.h"
#include "Assets/Documents/SceneDocuments.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "Ext/stb/stb_image_write.h"

#include "Assets/AssetDatabase.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/GpuResource.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/ImageCapture/PngCaptureEncoder.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include "Render/Vfx/VfxRenderFeature.h"
#include "Render/Vfx/VfxGpuRuntime.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/Scene.h"
#include "Scene/SceneStreamingSystem.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxCodec.h"
#include "Vfx/VfxSystem.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <mutex>
#include <regex>
#include <source_location>
#include <stdexcept>
#include <thread>

using namespace Ailu;
using namespace Ailu::Render;
namespace fs = std::filesystem;

namespace
{
    struct TestLogScope
    {
        TestLogScope() { LogMgr::Init(); }
        ~TestLogScope() { LogMgr::Shutdown(); }
    };

    struct CaptureResult
    {
        Ref<const ImageCaptureCpuImage> _image;
        String _error;
    };

    void Require(bool condition, StringView message, const std::source_location &location = std::source_location::current())
    {
        if (!condition) throw std::runtime_error(std::format("line {}: {}", location.line(), message));
    }

    void WriteText(const fs::path &path, StringView contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        Require(file && static_cast<bool>(file.write(contents.data(), static_cast<std::streamsize>(contents.size()))),
                "could not write isolated pipeline fixture file");
    }

    String EscapeJson(StringView value)
    {
        String escaped;
        escaped.reserve(value.size());
        for (char ch: value)
        {
            if (ch == '"' || ch == '\\') escaped.push_back('\\');
            if (ch == '\n')
            {
                escaped.append("\\n");
                continue;
            }
            if (ch == '\r')
            {
                escaped.append("\\r");
                continue;
            }
            escaped.push_back(ch);
        }
        return escaped;
    }

    Ref<VfxAsset> CreateEffect(StringView asset_uri, StringView json)
    {
        VfxEffectDesc description;
        VfxCodecResult codec_result;
        const bool decoded = DecodeVfxEffect(json, description, &codec_result);
        Require(decoded, codec_result._message);
        auto effect = MakeRef<VfxAsset>(String(asset_uri));
        effect->SetDescription(std::move(description));
        const auto created = AssetSystem::Get().Authoring().CreateAndSave(String(asset_uri), effect);
        Require(created._success && !created._guid.IsEmpty(), created._message.empty() ? "could not save VFX fixture asset" : created._message);
        return AssetSystem::Get().GetHandle<VfxAsset>(created._guid).ResolveMutableSnapshot();
    }

    CaptureResult Capture(RenderTexture *texture, const fs::path &output_dir, StringView name)
    {
        Require(texture != nullptr, "pipeline output texture is null");
        CaptureResult result;
        std::mutex result_mutex;
        ImageCaptureSequenceDesc sequence;
        sequence._output_directory = (output_dir / "memory-sink").wstring();
        sequence._memory_sink = [&](Ref<const ImageCaptureCpuImage> image, u64)
        {
            std::lock_guard lock(result_mutex);
            result._image = std::move(image);
        };
        const auto session = ImageCaptureService::BeginSequence(sequence);
        Require(session != 0u, "could not start ImageCaptureService memory capture");
        ImageCaptureTextureDesc source;
        source._debug_name = String(name);
        source._all_sub_resources = false;
        source._mip_level = source._array_slice = 0u;
        source._has_explicit_restore_state = true;
        source._restore_state = EResourceState::kRenderTarget;
        auto command = CommandBufferPool::Get("VFX pipeline smoke capture");
        const bool accepted = ImageCaptureService::TryCapture(session, *command, texture, source);
        GraphicsContext::Get().ExecuteCommandBuffer(command);
        CommandBufferPool::Release(command);
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Require(accepted, "ImageCaptureService rejected pipeline output");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (;;)
        {
            ImageCaptureService::Tick();
            {
                std::lock_guard lock(result_mutex);
                if (result._image != nullptr) break;
            }
            const auto status = ImageCaptureService::GetStatus(session);
            Require(status._state != EImageCaptureState::kFailed && status._state != EImageCaptureState::kCancelled && status._error.empty(),
                    status._error.empty() ? "ImageCaptureService failed" : status._error);
            Require(std::chrono::steady_clock::now() < deadline, "pipeline image capture timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ImageCaptureService::ReleaseMemorySession(session);
        {
            std::lock_guard lock(result_mutex);
            Require(result._image != nullptr && result._image->_width != 0u && result._image->_height != 0u, "captured pipeline image is empty");
            fs::create_directories(output_dir / "captures");
            String error;
            PngCaptureEncoder encoder;
            Require(encoder.Encode(*result._image, (output_dir / "captures" / (String(name) + ".png")).wstring(), error), error);
        }
        return result;
    }

    ECS::Entity AddEffect(SceneManagement::Scene &scene, const Guid &asset_guid, bool play_on_awake)
    {
        const auto entity = scene.AddObject("GPU effect");
        auto &registry = scene.GetRegister();
        auto *transform = registry.GetComponent<ECS::TransformComponent>(entity);
        Require(transform != nullptr, "fixture transform unavailable");
        transform->SetLocalPosition(Vector3f(0.0f, 0.0f, 2.0f));
        auto &component = registry.AddComponent<ECS::VfxComponent>(entity);
        component._asset_guid = asset_guid;
        component._play_on_awake = play_on_awake;
        registry.ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
        return entity;
    }

    Ref<VfxAsset> MakeFixtureVfxAsset(const char *uri, const Vector4f &color, bool extended = false, bool gpu_backend = true)
    {
        auto asset = MakeRef<VfxAsset>(uri);
        VfxEffectDesc effect;
        auto &emitter = effect._emitters.front();
        emitter._backend = gpu_backend ? EVfxBackend::kGpu : EVfxBackend::kCpu;
        emitter._space = EVfxSimulationSpace::kWorld;
        emitter._capacity = 16u;
        emitter._duration = 20.0f;
        emitter._bounds = VfxEmitterBounds{Vector3f(-4.0f), Vector3f(4.0f)};
        emitter._emission._bursts = {{0.0f, 1u}};
        emitter._initialize._lifetime = {20.0f, 20.0f};
        emitter._initialize._speed = {0.0f, 0.0f};
        emitter._initialize._color = color;
        emitter._renderers.front()._blend = EVfxBlendMode::kPremultiplied;
        emitter._renderers.front()._sort = EVfxSortMode::kNone;
        if (extended)
        {
            emitter._space = EVfxSimulationSpace::kLocal;
            emitter._initialize._speed = {0.25f, 0.25f};
            emitter._initialize._direction = Vector3f(1.0f,0.0f,0.0f);
            emitter._initialize._size_x = {0.5f,0.5f};
            emitter._initialize._size_y = {0.25f,0.25f};
            emitter._update._size_over_lifetime._keys = {{0.0f,0.7f},{0.5f,1.3f},{1.0f,0.4f}};
            emitter._update._color_over_lifetime._keys = {{0.0f,Vector4f(1.0f)},{1.0f,Vector4f(0.5f,0.8f,0.3f,0.5f)}};
            emitter._renderers.front()._type = EVfxRendererType::kStretchedBillboard;
            VfxParameterDesc size_parameter;
            size_parameter._name = "Size";
            size_parameter._bindings = {{emitter._id,EVfxParameterTarget::kSizeMultiplier}};
            effect._parameters = {size_parameter};
        }
        asset->SetDescription(std::move(effect));
        auto saved = AssetSystem::Get().Authoring().CreateAndSave(uri, asset);
        Require(saved._success && !saved._guid.IsEmpty(), saved._message);
        return AssetSystem::Get().GetHandle<VfxAsset>(saved._guid).ResolveMutableSnapshot();
    }

    void RenderOnly(RenderPipeline &pipeline)
    {
        pipeline.Render();
        auto &graphics = GraphicsContext::Get();
        const auto frame = graphics.GetProducingFrameId();
        graphics.EndFrame();
        // Match Application's PresentFrame/EndFrame contract; backend terminal runs FrameCleanup.
        graphics.SealSubmissionFrame();
        graphics.WaitForSubmissionFrame(frame);
        graphics.WaitForGpu();
    }

    void RunPipelineCases(const fs::path &output, bool extended)
    {
        auto active_asset = MakeFixtureVfxAsset("project://Vfx/ActiveGpu.alasset", Vector4f(1.0f,0.0f,0.0f,1.0f), extended);
        auto preview_asset = MakeFixtureVfxAsset("project://Vfx/PreviewGpu.alasset", Vector4f(0.0f,1.0f,0.0f,1.0f), extended);
        Require(active_asset && preview_asset, "could not resolve GPU fixture assets");
        auto scene = MakeRef<SceneManagement::Scene>("GpuPipelineActive");
        const ECS::Entity camera_entity = scene->AddObject("Main Camera");
        scene->GetRegister().GetComponent<ECS::TagComponent>(camera_entity)->_tag = "MainCamera";
        auto &camera = scene->GetRegister().AddComponent<ECS::CCamera>(camera_entity)._camera;
        camera.Near(0.1f);
        camera.Far(100.0f);
        camera._is_scene_camera = false;
        camera.LookTo(Vector3f::kForward, Vector3f::kUp);
        scene->GetRegister().GetComponent<ECS::TransformComponent>(camera_entity)->SetLocalPosition(Vector3f(0.0f,0.0f,-2.0f));
        auto &postprocess = scene->GetRegister().AddComponent<ECS::PostprocessVolumeComponent>(camera_entity);
        postprocess._is_global = true;
        postprocess._settings._bloom._enabled = false;
        postprocess._settings._tone_mapping._mode = EToneMappingMode::kNone;
        const auto active_entity = AddEffect(*scene, AssetSystem::Get().GetAssetGuid(active_asset.get()), false);
        auto document = MakeRef<SceneAssetDocument>();
        Require(SceneManagement::EntitySerializer::BuildSceneDocument(*scene,*document), "capture GPU active scene fixture");
        const auto saved_scene=AssetSystem::Get().Authoring().CreateAndSave("project://Scenes/VfxGpuPipelineSmoke.almap",document);
        Require(saved_scene._success && AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "save GPU active scene fixture failed");
        auto independent = MakeRef<SceneManagement::Scene>("GpuPipelineIndependentPreview");
        const auto preview_entity = AddEffect(*independent, AssetSystem::Get().GetAssetGuid(preview_asset.get()), false);

        auto &manager = SceneManagement::SceneMgr::Get();
        auto pipeline = std::make_unique<RenderPipeline>();
        RenderPipeline::Register(pipeline.get());
        // The standalone native Application does not execute EditorApp's
        // billboard initialization. Use the same production shader and camera
        // icon material so the actual SceneView GizmoPass is enabled.
        Ref<Shader> billboard_shader;
        if (extended)
        {
            auto &resources=AssetSystem::Get();
            billboard_shader=resources.LoadSnapshot<Shader>("engine://Shaders/hlsl/billboard.alasset");
            Require(billboard_shader!=nullptr,"Editor billboard shader unavailable");
            const auto create_billboard=[&](const String &name,const String &icon)
            {
                const String uri="engine://Icons/"+icon+".alasset";
                Require(resources.LoadSnapshot<Texture2D>(uri)!=nullptr,"Editor billboard icon unavailable");
                auto material=MakeRef<Material>(billboard_shader.get(),name);
                material->SetTexture("_MainTex",uri);
                return material;
            };
            BillboardMaterials mats;
            mats._point_light=create_billboard("PointLightBillboard","point_light");
            mats._directional_light=create_billboard("DirectionalLightBillboard","directional_light");
            mats._spot_light=create_billboard("SpotLightBillboard","spot_light");
            mats._area_light=create_billboard("AreaLightBillboard","area_light");
            mats._camera=create_billboard("CameraBillboard","camera");
            mats._light_probe=create_billboard("LightProbeBillboard","light_probe");
            pipeline->GetRenderer()->SetBillboardMaterials(std::move(mats));
        }
        try
        {
            manager.OpenTemporaryScene(scene);
            manager.EnterPlayMode();
            manager.Tick(0.0f);
            auto *active = manager.ActiveScene();
            Require(active != nullptr && active != scene.get(), "normal active scene clone unavailable");
            auto &active_registry = active->GetRegister();
            auto *active_system = active_registry.GetSystem<ECS::VfxSystem>();
            const auto runtime_entity = active->FindEntity(scene->GetEntityGuid(active_entity));
            String error;
            Require(active_system && runtime_entity != ECS::kInvalidEntity &&
                    active_system->Control(active_registry, runtime_entity, ECS::EVfxPlaybackAction::kPlay, error), "active GPU play failed");
            active_system->Update(active_registry, 0.0f);
            active_system->Update(active_registry, 0.0f);

            auto &preview_registry = independent->GetRegister();
            auto *preview_system = preview_registry.GetSystem<ECS::VfxSystem>();
            Require(preview_system && preview_system->BindPreview(preview_registry, preview_entity, preview_asset, 1u, 1u,
                                                                 VfxSimulationConfig{}, false, 0u, error), "independent GPU preview bind failed");
            preview_system->Update(preview_registry, 0.0f);
            preview_system->Update(preview_registry, 0.0f);

            auto active_output = RenderTexture::Create(128u,128u,"GpuPipelineActiveCapture",ERenderTargetFormat::kDefault,false,true);
            auto preview_a = RenderTexture::Create(128u,128u,"GpuPipelinePreviewA",ERenderTargetFormat::kDefault,false,true);
            auto preview_b = RenderTexture::Create(128u,128u,"GpuPipelinePreviewB",ERenderTargetFormat::kDefault,false,true);
            auto scene_view = extended ? RenderTexture::Create(128u,128u,"M2SceneView",ERenderTargetFormat::kDefault,false,true) : nullptr;
            Require(active_output && preview_a && preview_b, "independent capture outputs unavailable");
            Camera active_capture, preview_capture_a, preview_capture_b, scene_camera;
            const auto configure = [](Camera &c, RenderTexture *target, const Vector3f &position)
            {
                c.Type(ECameraType::kOrthographic);
                c.Size(4.0f);
                c.Near(0.1f);
                c.Far(100.0f);
                c.Position(position);
                c.LookTo(Vector3f::kForward, Vector3f::kUp);
                c.OutputSize(128u,128u);
                c.TargetTexture(target);
                c._is_scene_camera = false;
            };
            configure(active_capture,active_output.get(),Vector3f(0.0f,0.0f,-2.0f));
            configure(preview_capture_a,preview_a.get(),Vector3f(0.0f,0.0f,-2.0f));
            configure(preview_capture_b,preview_b.get(),Vector3f(0.5f,0.0f,-2.0f));
            if (extended)
            {
                Require(scene_view != nullptr, "M2 SceneView output unavailable");
                configure(scene_camera,scene_view.get(),Vector3f(0.0f,0.0f,-2.0f));
                scene_camera._is_scene_camera = true;
                pipeline->SetPreviewCamera(&scene_camera,scene_view.get());
                Require(pipeline->HasPreviewCamera(), "real SceneView preview registration failed");
            }

            RenderRequest capture_request = MakeCameraRenderRequest();
            capture_request._enable_shadows = false;
            capture_request._force_deferred_lit = true;
            capture_request._override_background = true;
            capture_request._background_color = Vector4f(0.0f,0.0f,0.0f,1.0f);
            capture_request._override_exposure = true;
            u32 recorded = 0u;
            const auto recorded_callback = [&](bool valid)
            {
                Require(valid,"pipeline capture failed to record actual view");
                ++recorded;
            };
            const auto enqueue = [&]
            {
                recorded=0u;
                Require(pipeline->SubmitCapture(*active,active_capture,capture_request,{}, {},recorded_callback)!=0u,
                        "active extra capture rejected");
                Require(pipeline->SubmitCapture(std::static_pointer_cast<const SceneManagement::Scene>(independent),preview_capture_a,capture_request,
                                                 {}, {}, recorded_callback)!=0u, "first independent preview capture rejected");
                Require(pipeline->SubmitCapture(std::static_pointer_cast<const SceneManagement::Scene>(independent),preview_capture_b,capture_request,
                                                 {}, {}, recorded_callback)!=0u, "second independent preview capture rejected");
            };
            ECS::VfxRuntimeSnapshot active_before, preview_before, active_after, preview_after;
            Require(active_system->Inspect(active_registry,runtime_entity,active_before,error) &&
                    preview_system->Inspect(preview_registry,preview_entity,preview_before,error), "producer state inspection failed");
            enqueue();
            RenderOnly(*pipeline);
            Require(recorded==3u && manager.ActiveScene()==active, "independent captures modified or skipped active scene");
            auto *runtime = pipeline->GetVfxGpuRuntime();
            Require(runtime != nullptr, "production render pipeline missing GPU VFX runtime");
            const auto first = runtime->GetDiagnostics();
            WriteText(output / "initial-dispatch.json",std::format("{{\"dispatches\":{},\"indirect_commands\":{},\"pools\":{},\"rejected\":{},\"logical_bytes\":{}}}",
                      first._submitted_dispatches,first._submitted_indirect_commands,first._pool_count,first._rejected_emitters,first._logical_pool_bytes));
            const u32 view_count = extended ? 5u : 4u;
            Require(first._pool_count==2u && first._submitted_indirect_commands==view_count && first._rejected_emitters==0u &&
                    first._submitted_dispatches==14u+2u*view_count,"expected one 7-dispatch initial sequence per scene and 2 cull dispatches per view");
            enqueue();
            RenderOnly(*pipeline);
            const auto second = runtime->GetDiagnostics();
            WriteText(output / "repeated-dispatch.json",std::format("{{\"dispatches\":{},\"indirect_commands\":{},\"pools\":{},\"rejected\":{}}}",
                      second._submitted_dispatches,second._submitted_indirect_commands,second._pool_count,second._rejected_emitters));
            Require(recorded==3u && second._pool_count==2u && second._submitted_indirect_commands==view_count && second._submitted_dispatches==2u*view_count &&
                    second._rejected_emitters==0u,"unchanged producer incorrectly performed simulation per view");
            Require(active_system->Inspect(active_registry,runtime_entity,active_after,error) &&
                    preview_system->Inspect(preview_registry,preview_entity,preview_after,error) &&
                    active_before._simulation_time==active_after._simulation_time && preview_before._simulation_time==preview_after._simulation_time,
                    "recording multiple views advanced owner simulation timeline");

            auto active_image=Capture(active_output.get(),output,"gpu-pipeline-active");
            auto image_a=Capture(preview_a.get(),output,"gpu-pipeline-preview-a");
            auto image_b=Capture(preview_b.get(),output,"gpu-pipeline-preview-b");
            Require(active_image._image && image_a._image && image_b._image,"production pipeline readback incomplete");
            if (extended)
            {
                Require(pipeline->GetGameViewTarget() != nullptr,"real GameView output missing");
                auto scene_image = Capture(scene_view.get(),output,"m2-scene-view");
                Require(scene_image._image != nullptr,"real SceneView capture missing");
                // Force true per-view fence sampling, not a fabricated visible count.
                runtime->SetReadbackEnabled(true);
                const auto capture_telemetry = [&](ECS::VfxSystem *system, auto &registry, ECS::Entity entity)
                {
                    ECS::VfxRuntimeSnapshot snapshot;
                    Require(system->Inspect(registry,entity,snapshot,error) && snapshot._gpu_emitters.size()==1,
                            "M2 GPU view telemetry unavailable");
                    const auto t = snapshot._gpu_emitters.front();
                    Require(t._completed_valid && t._actual_counts_available && t._completed_tick==t._scheduled_tick &&
                            t._alive==1u && t._free_count==15u,"fence-qualified emitter counts or tick invalid");
                    return t;
                };
                enqueue(); RenderOnly(*pipeline);
                const auto a0=capture_telemetry(active_system,active_registry,runtime_entity);
                const auto b0=capture_telemetry(preview_system,preview_registry,preview_entity);
                Require(a0._views.size()>=3u && b0._views.size()>=2u,"not all production view owners published actual args");
                // A changed camera position, perspective FOV and physical render extent
                // must not create any emitter simulation work or invalidate a live particle.
                auto resized = RenderTexture::Create(192u,96u,"M2ResizedCapture",ERenderTargetFormat::kDefault,false,true);
                Require(resized != nullptr,"M2 resized target unavailable");
                active_capture.TargetTexture(resized.get());
                active_capture.OutputSize(192u,96u);
                active_capture.Type(ECameraType::kPerspective);
                active_capture.VerticalFov(52.0f);
                active_capture.Position(Vector3f(0.25f,0.1f,-3.0f));
                preview_capture_a.Type(ECameraType::kPerspective);
                preview_capture_a.VerticalFov(65.0f);
                preview_capture_a.Position(Vector3f(-0.2f,0.0f,-3.0f));
                scene_camera.Type(ECameraType::kPerspective);
                scene_camera.VerticalFov(48.0f);
                scene_camera.Position(Vector3f(0.1f,0.1f,-2.5f));
                pipeline->SetPreviewCamera(&scene_camera,scene_view.get());
                enqueue(); RenderOnly(*pipeline);
                const auto changed = runtime->GetDiagnostics();
                Require(recorded==3u && changed._pool_count==2u && changed._submitted_dispatches==2u*view_count &&
                        changed._submitted_indirect_commands==view_count && changed._rejected_emitters==0u,
                        "camera/FOV/extent change incorrectly advanced simulation or lost an actual view");
                const auto a1 = capture_telemetry(active_system,active_registry,runtime_entity);
                const auto b1 = capture_telemetry(preview_system,preview_registry,preview_entity);
                Require(a0._epoch==a1._epoch && b0._epoch==b1._epoch && a0._completed_tick==a1._completed_tick &&
                        b0._completed_tick==b1._completed_tick && a0._spawned==a1._spawned && b0._spawned==b1._spawned &&
                        a0._died==a1._died && b0._died==b1._died,"camera/FOV/extent changed completed tick or survival");
                auto changed_image=Capture(resized.get(),output,"m2-resized-perspective-capture");
                Require(changed_image._image!=nullptr,"changed extent readback failed");
                WriteText(output/"m2-views-telemetry.json",std::format("{{\"views\":{},\"active_view_samples\":{},\"preview_view_samples\":{},\"completed_tick\":{},\"alive_per_owner\":1,\"dispatches_after_camera_change\":{},\"indirect_after_camera_change\":{},\"new_extent\":[192,96]}}",
                          view_count,a1._views.size(),b1._views.size(),a1._completed_tick,changed._submitted_dispatches,changed._submitted_indirect_commands));
                runtime->SetReadbackEnabled(false);
                pipeline->SetPreviewCamera(nullptr,nullptr);
            }
            // The HDR pixel oracle lives in VfxGpuRenderSmoke; this fixture proves real scene scheduling and native pipeline output transport.
            runtime->ReleaseSceneGpuVfx(independent->ID());
            Require(runtime->GetDiagnostics()._pool_count==1u,"independent preview release removed the wrong scene or leaked a pool");
            runtime->ReleaseSceneGpuVfx(active->ID());
            Require(runtime->GetDiagnostics()._pool_count==0u,"active scene release left a GPU pool");
            manager.ExitPlayMode();
            GraphicsContext::Get().WaitForGpu();
            manager.ReleaseRetiredRuntimeScene();
            manager.CloseTemporaryScene();
            GraphicsContext::Get().WaitForGpu();
            pipeline.reset();
            RenderPipeline::Register(nullptr);
        }
        catch(...)
        {
            if (manager.IsPlaying()) manager.ExitPlayMode();
            if (manager.IsSimulating()) manager.ExitSimulateMode();
            manager.CloseTemporaryScene();
            GraphicsContext::Get().WaitForGpu();
            pipeline.reset();
            RenderPipeline::Register(nullptr);
            throw;
        }
    }

    void RunStreamingCases(const fs::path &output)
    {
        // This is the disposable M2 test project initialized by wmain, never the user's project.
        const auto root=fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m2");
        const auto relative=fs::weakly_canonical(output).lexically_relative(root);
        Require(!relative.empty() && !relative.is_absolute() && *relative.begin()!=L"..",
                "streaming fixture must be under the M2 artifact root");
        const auto owned_asset_path = [&](const char *uri, const fs::path &expected)
        {
            Require(fs::weakly_canonical(fs::path(AssetSystem::GetResSysPath(uri))) ==
                    fs::weakly_canonical(output / "project" / "Assets" / expected),
                    "streaming fixture refused any write outside its isolated F: Assets directory");
        };
        owned_asset_path("project://Vfx/StreamGpu.alasset","Vfx/StreamGpu.alasset");
        owned_asset_path("project://Vfx/StreamCpu.alasset","Vfx/StreamCpu.alasset");
        owned_asset_path("project://Scenes/M2Streaming.almap","Scenes/M2Streaming.almap");
        auto asset = MakeFixtureVfxAsset("project://Vfx/StreamGpu.alasset",Vector4f(0.7f,0.3f,1.0f,1.0f),true);
        auto cpu_asset = MakeFixtureVfxAsset("project://Vfx/StreamCpu.alasset",Vector4f(0.3f,0.7f,1.0f,1.0f),true,false);
        Require(asset!=nullptr && cpu_asset!=nullptr,"streaming VFX assets unavailable");
        auto authored = MakeRef<SceneManagement::Scene>("M2 GPU streaming");
        auto &resources=AssetSystem::Get();
        const auto gpu_guid=resources.GetAssetGuid(asset.get()), cpu_guid=resources.GetAssetGuid(cpu_asset.get());
        const auto entity=AddEffect(*authored,gpu_guid,true);
        const auto cpu_entity=AddEffect(*authored,cpu_guid,true);
        const auto guid=authored->GetEntityGuid(entity);
        const auto cpu_entity_guid=authored->GetEntityGuid(cpu_entity);
        EntityStreamingSettings policy;
        policy._policy=static_cast<u8>(EEntityStreamingPolicy::kManual);
        Require(authored->SetEntityStreamingSettings(guid,policy) && authored->SetEntityStreamingSettings(cpu_entity_guid,policy) &&
                authored->SetStreamingEnabled(true),
                "authoring manual streaming group failed");
        auto document=MakeRef<SceneAssetDocument>();
        String error;
        const bool captured=SceneManagement::EntitySerializer::BuildSceneDocument(*authored,*document,&error);
        Require(captured,"streaming scene capture failed: "+error);
        const auto saved=AssetSystem::Get().Authoring().CreateAndSave("project://Scenes/M2Streaming.almap",document);
        Require(saved._success && AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject),"isolated streaming scene save failed");
        auto &manager=SceneManagement::SceneMgr::Get();
        auto pipeline=std::make_unique<RenderPipeline>();
        RenderPipeline::Register(pipeline.get());
        Require(manager.OpenPlayerScene("project://Scenes/M2Streaming.almap",&error),"open real streaming Player scene: "+error);
        auto *scene=manager.ActiveScene();
        Require(scene && manager.Streaming() && scene->FindEntity(guid)==ECS::kInvalidEntity &&
                scene->FindEntity(cpu_entity_guid)==ECS::kInvalidEntity,"manual emitter eagerly instantiated");
        auto *runtime=pipeline->GetVfxGpuRuntime();
        runtime->SetReadbackEnabled(true);
        const auto gpu_handle=resources.GetHandle<VfxAsset>(gpu_guid),cpu_handle=resources.GetHandle<VfxAsset>(cpu_guid);
        const auto pin_count=[&](const auto &handle){return resources.GetAssetRegistry().QueryResidency(handle)._pin_count;};
        const auto gpu_pins_before=pin_count(gpu_handle),cpu_pins_before=pin_count(cpu_handle);
        auto load = [&]()
        {
            auto request=manager.Streaming()->RequestLoad(guid);
            Require(request && manager.WaitForStreamingReady(10.0f,&error),"real streaming load failed: "+error);
            auto e=scene->FindEntity(guid);
            Require(e!=ECS::kInvalidEntity,"manual VFX group not committed");
            auto &registry=scene->GetRegister();
            auto *system=registry.GetSystem<ECS::VfxSystem>();
            Require(system!=nullptr,"streamed VFX system missing");
            registry.ExecutePhase(ECS::ESystemPhase::kTransform,0.0f);
            system->Update(registry,0.0f);
            RenderOnly(*pipeline);
            ECS::VfxRuntimeSnapshot snapshot;
            Require(system->Inspect(registry,e,snapshot,error) && snapshot._gpu_emitters.size()==1,
                    "streamed GPU emitter not inspectable: "+error);
            const auto &t=snapshot._gpu_emitters.front();
            Require(t._actual_counts_available && t._completed_valid && t._alive==1u && pin_count(gpu_handle)>gpu_pins_before &&
                    t._completed_tick==t._scheduled_tick && runtime->GetDiagnostics()._pool_count==1u,
                    "streamed GPU emitter failed actual fence completion");
            return std::tuple{request,e,t._epoch,t._entity_identity};
        };
        const auto [request1,entity1,epoch1,identity1]=load();
        manager.Streaming()->ReleaseRequest(request1);
        Require(manager.WaitForStreamingReady(10.0f,&error) && scene->FindEntity(guid)==ECS::kInvalidEntity,
                "real streaming unload failed: "+error);
        scene->GetRegister().GetSystem<ECS::VfxSystem>()->Update(scene->GetRegister(),0.0f);
        RenderOnly(*pipeline);
        Require(runtime->GetDiagnostics()._pool_count==0u && runtime->GetDiagnostics()._logical_pool_bytes==0u,
                "streamed GPU emitter pool remained active after fence");
        const auto [request2,entity2,epoch2,identity2]=load();
        Require(entity1!=entity2 && (epoch1!=epoch2 || identity1!=identity2),"streamed reload reused stale ECS/GPU identity");
        manager.Streaming()->ReleaseRequest(request2);
        Require(manager.WaitForStreamingReady(10.0f,&error),"final streaming release failed: "+error);
        scene->GetRegister().GetSystem<ECS::VfxSystem>()->Update(scene->GetRegister(),0.0f);
        RenderOnly(*pipeline);
        Require(runtime->GetDiagnostics()._pool_count==0u && runtime->GetDiagnostics()._logical_pool_bytes==0u,
                "final streamed GPU pool remained active after fence");
        Require(pin_count(gpu_handle)==gpu_pins_before,"streamed GPU dependency pin did not return to initial count");
        auto load_cpu=[&]()
        {
            const auto request=manager.Streaming()->RequestLoad(cpu_entity_guid);
            Require(request && manager.WaitForStreamingReady(10.0f,&error),"CPU VFX streaming load failed: "+error);
            const auto e=scene->FindEntity(cpu_entity_guid);
            auto &registry=scene->GetRegister();
            auto *system=registry.GetSystem<ECS::VfxSystem>();
            Require(e!=ECS::kInvalidEntity && system!=nullptr,"CPU streaming VFX owner missing");
            registry.ExecutePhase(ECS::ESystemPhase::kTransform,0.0f);
            system->Update(registry,0.0f);
            RenderOnly(*pipeline);
            ECS::VfxRuntimeSnapshot snapshot;
            Require(system->Inspect(registry,e,snapshot,error) && !snapshot._gpu_backend &&
                    snapshot._diagnostics._alive==1u && runtime->GetDiagnostics()._pool_count==0u &&
                    pin_count(cpu_handle)>cpu_pins_before,"CPU VFX streaming did not simulate or allocated a GPU emitter pool");
            return std::pair{request,e};
        };
        const auto [cpu_request1,cpu_e1]=load_cpu();
        manager.Streaming()->ReleaseRequest(cpu_request1);
        Require(manager.WaitForStreamingReady(10.0f,&error) && scene->FindEntity(cpu_entity_guid)==ECS::kInvalidEntity,"CPU stream release failed");
        scene->GetRegister().GetSystem<ECS::VfxSystem>()->Update(scene->GetRegister(),0.0f);
        RenderOnly(*pipeline);
        Require(pin_count(cpu_handle)==cpu_pins_before,"CPU VFX asset pin leaked after unload");
        const auto [cpu_request2,cpu_e2]=load_cpu();
        Require(cpu_e1!=cpu_e2,"CPU streaming reload reused stale ECS handle");
        manager.Streaming()->ReleaseRequest(cpu_request2);
        Require(manager.WaitForStreamingReady(10.0f,&error),"final CPU streaming release failed");
        scene->GetRegister().GetSystem<ECS::VfxSystem>()->Update(scene->GetRegister(),0.0f);
        RenderOnly(*pipeline);
        Require(pin_count(cpu_handle)==cpu_pins_before && runtime->GetDiagnostics()._pool_count==0u,"CPU streaming final release leaked resources");
        WriteText(output/"m2-streaming.json",std::format("{{\"gpu_load_unload_reload\":true,\"cpu_load_unload_reload\":true,\"dependency_pins_returned\":true,\"fresh_identity\":true,\"old_epoch\":{},\"new_epoch\":{},\"pool_count_after_release\":0,\"logical_bytes_after_release\":0}}",epoch1,epoch2));
        manager.ExitPlayMode();
        GraphicsContext::Get().WaitForGpu();
        manager.ReleaseRetiredRuntimeScene();
        pipeline.reset();
        RenderPipeline::Register(nullptr);
    }

    void WriteReport(const fs::path &output, StringView stage, StringView detail)
    {
        WriteText(output / "VfxGpuPipelineSmoke-report.json",
                  std::format("{{\"status\":\"{}\",\"detail\":\"{}\",\"performance\":\"NOT_MEASURED\"}}\n",EscapeJson(stage),EscapeJson(detail)));
    }
} // namespace
int wmain(int argc, wchar_t **argv)
{
    TestLogScope log_scope;
    Application app;
    bool app_initialized = false;
    bool native_report_enabled = false;
    fs::path report_output;
    try
    {
        Require(argc == 3 || argc == 4 || (argc == 5 && std::wstring_view(argv[4]) == L"--m2-extended"),
                "usage: VfxGpuPipelineSmoke <fresh-output-directory> <engine-res-root> [M1/M2-cache-source [--m2-extended]]");
        const bool extended = argc==5;
        const fs::path output = fs::absolute(argv[1]);
        report_output = output;
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(output.root_name()==fs::path(L"F:"), "M1 artifacts must remain on F:");
        Require(!fs::exists(output) || fs::is_empty(output), "VfxGpuPipelineSmoke requires a fresh task artifact directory");
        fs::create_directories(output / "Engine");
        fs::create_directories(output / "project" / "Assets" / "Scenes");
        fs::create_directories(output / "project" / "Library" / "ShaderDDC");
        fs::create_directories(output / "Cache" / "ShaderDDC");
        WriteText(output / "project" / "Library" / "AssetDatabase.json", R"({"assets":[]})");
        WriteText(output / "project" / "Smoke.ailuproject", R"({"_file_version":1,"_project_name":"VFX Pipeline Smoke",)"
                                                            R"("_project_guid":"b731604e-3269-4674-962d-b85679f11234",)"
                                                            R"("_startup_scene":"Assets/Scenes/VfxGpuPipelineSmoke.almap"})");
        WriteText(output / "Engine" / "assetdb.alasset", R"({"assets":[]})");
        WriteText(output / "EngineConfig.json",
                  R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,"MaxRenderObjectPerTask":512,"isMultiThreadRender":false,
                    "enable_graphics_job":false,"EnableCpuStateBatchedSubmission":true,"EnableIncrementalGraphicsBinding":true,
                    "_enable_d3d12_debug_layer":true,"_enable_rdc":false,"_enable_pix":false})");
        fs::current_path(output);
        if (argc >= 4)
        {
            const fs::path seed = fs::weakly_canonical(fs::path(argv[3]));
            const fs::path m1_root = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m1");
            const fs::path m2_root=fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m2");
            const auto rel=seed.lexically_relative(m1_root);
            const auto rel2=seed.lexically_relative(m2_root);
            const auto under=[](const fs::path &p){return !p.empty()&&!p.is_absolute()&&*p.begin()!=L"..";};
            Require((under(rel)||under(rel2))&&fs::is_directory(seed / "shader_artifacts"),
                    "warm cache must be an existing M1/M2 artifact source");
            fs::create_directories(output / "Cache");
            fs::copy(seed / "shader_artifacts", output / "Cache" / "shader_artifacts", fs::copy_options::recursive);
            WriteText(output / "cache-seed.txt", seed.generic_string());
        }
        Application::SetAppCachePath((output / "Cache").wstring());
        Application::SetEngineConfigPath((output / "EngineConfig.json").wstring());
        const fs::path native_report = output / "D3D12Validation.json";
        Require(_putenv_s("AILU_D3D12_VALIDATION_REPORT", native_report.string().c_str()) == 0, "could not configure native validation output");
        native_report_enabled = true;

        ApplicationDesc app_desc;
        app_desc._window_width = app_desc._window_height = app_desc._gameview_width = app_desc._gameview_height = 128u;
        ApplicationInitContext init;
        init._project_file_path = (output / "project" / "Smoke.ailuproject").wstring();
        init._runtime_engine_root = engine_res.wstring();
        init._graphics_mode = EApplicationGraphicsMode::kOffscreen;
        init._batch = true;
        init._enable_audio = false;
        Require(app.Initialize(app_desc, init) == 0, "DX12 offscreen Application initialization failed");
        app_initialized = true;
        app.SetMultiThreadRendering(false);

        RunPipelineCases(output,extended);
        if (extended)
            RunStreamingCases(output);
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();

        app.Finalize();
        app_initialized = false;
        _putenv_s("AILU_D3D12_VALIDATION_REPORT", "");
        native_report_enabled = false;

        std::ifstream native_file(native_report, std::ios::binary);
        const String native_validation((std::istreambuf_iterator<char>(native_file)), std::istreambuf_iterator<char>());
        Require(native_validation.find(R"json("completed":true)json") != String::npos && native_validation.find(R"json("errors":0)json") != String::npos,
                "D3D12 validation report is incomplete or contains errors");
        std::smatch warning_match;
        const std::regex warning_pattern(R"("warnings":([0-9]+))");
        Require(std::regex_search(native_validation, warning_match, warning_pattern), "D3D12 warning count is missing from validation report");
        const fs::path native_messages = native_report.string() + ".messages.log";
        Require(fs::exists(native_messages), "D3D12 raw message classification log is missing");
        const String report_detail = extended
                 ? "M2 extended actual pipeline 5 views including SceneView/GameView/Preview/Capture, camera/FOV/extent and actual streaming load/unload/reload, native_errors=0"
                 : "active+independent preview actual pipeline, 4 views, one initial sequence per scene, no producer time advance, native_errors=0";
        WriteReport(output, "PASS", report_detail);
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "VfxGpuPipelineSmoke BLOCKED: " << error.what() << '\n';
        if (app_initialized)
        {
            auto &scene_manager = SceneManagement::SceneMgr::Get();
            if (scene_manager.IsPlaying()) scene_manager.ExitPlayMode();
            if (scene_manager.IsSimulating()) scene_manager.ExitSimulateMode();
            scene_manager.CloseTemporaryScene();
            GraphicsContext::Get().WaitForGpu();
            app.Finalize();
        }
        if (native_report_enabled) _putenv_s("AILU_D3D12_VALIDATION_REPORT", "");
        if (!report_output.empty()) WriteReport(report_output, "BLOCKED", error.what());
        return 2;
    }
}
