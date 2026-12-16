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
#include "Render/Texture.h"
#include "Render/Vfx/VfxRenderFeature.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/Scene.h"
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

    struct FixtureAssets
    {
        Ref<VfxAsset> _fountain;
        Ref<VfxAsset> _explosion;
        Ref<VfxAsset> _fire;
    };

    FixtureAssets CreateFixtureAssets()
    {
        FixtureAssets assets;
        assets._fountain = CreateEffect("project://Vfx/Fountain.alasset", R"json({
            "seed":11,"emitters":[{"name":"Fountain","backend":"cpu","space":"world","capacity":128,
            "duration":3,"loop":true,"emission":{"rate":24},"initialize":{"shape":{"type":"cone","angle_degrees":18},
            "lifetime":1.8,"speed":2.4,"size":[0.12,0.12],"color":[0.25,0.7,1,0.8]},
            "update":{"gravity":[0,-3,0],"color_over_lifetime":[{"t":0,"color":[0.25,0.7,1,0.9]},
            {"t":1,"color":[0.1,0.3,1,0]}]},"renderers":[{"type":"stretched_billboard","blend":"alpha","sort":"back_to_front"}]}]})json");
        assets._explosion = CreateEffect("project://Vfx/Explosion.alasset", R"json({
            "seed":23,"emitters":[{"name":"Burst","backend":"cpu","space":"world","capacity":96,"duration":0.2,
            "loop":false,"emission":{"rate":0,"bursts":[{"time":0,"count":48}]},
            "initialize":{"shape":{"type":"sphere","radius":0.4,"distribution":"surface"},"lifetime":1.2,
            "speed":3.5,"size":[0.18,0.18],"color":[3,0.7,0.12,1]},"update":{"gravity":[0,-0.5,0],
            "color_over_lifetime":[{"t":0,"color":[3,0.7,0.12,1]},{"t":1,"color":[0.2,0.02,0,0]}]},
            "renderers":[{"type":"billboard","blend":"additive","sort":"none"}]}]})json");
        assets._fire = CreateEffect("project://Vfx/Fire.alasset", R"json({
            "seed":37,"emitters":[{"name":"Fire","backend":"cpu","space":"local","capacity":160,"duration":2,
            "loop":true,"emission":{"rate":36},"initialize":{"shape":{"type":"cone","angle_degrees":12},"lifetime":1,
            "speed":1.4,"size":[0.2,0.35],"color":[2.2,0.45,0.06,0.95]},"update":{"gravity":[0,0.7,0],
            "color_over_lifetime":[{"t":0,"color":[2.2,0.45,0.06,0.95]},{"t":1,"color":[0.25,0.03,0,0]}]},
            "renderers":[{"type":"billboard","blend":"premultiplied","sort":"back_to_front"}]}]})json");
        return assets;
    }

    ECS::Entity AddEffect(SceneManagement::Scene &scene, String name, const Guid &asset_guid, const Vector3f &position)
    {
        const ECS::Entity entity = scene.AddObject(std::move(name));
        auto *transform = scene.GetRegister().GetComponent<ECS::TransformComponent>(entity);
        Require(transform != nullptr, "VFX scene entity has no transform");
        transform->SetLocalPosition(position);
        auto &component = scene.GetRegister().AddComponent<ECS::VfxComponent>(entity);
        component._asset_guid = asset_guid;
        component._play_on_awake = true;
        return entity;
    }

    void SaveScene(SceneManagement::Scene &scene)
    {
        auto document = MakeRef<SceneAssetDocument>();
        Require(SceneManagement::EntitySerializer::BuildSceneDocument(scene, *document), "capture explicit VFX pipeline Scene");
        const auto result = AssetSystem::Get().Authoring().CreateAndSave("project://Scenes/VfxPipelineSmoke.almap", document);
        Require(result._success && !result._guid.IsEmpty(), result._message.empty() ? "could not save VFX fixture scene" : result._message);
        Require(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "could not persist isolated VFX project asset index");
    }

    void UnregisterFixtureAsset(StringView asset_uri)
    {
        const auto asset = AssetSystem::Get().Database().Find(asset_uri);
        Require(asset.has_value(), "saved VFX pipeline fixture asset was not registered");
        AssetSystem::Get().Unregister(asset->_guid);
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

    f64 ImageEnergy(const ImageCaptureCpuImage &image, bool halo_only = false)
    {
        Require(image._sub_resources.size() == 1u, "expected one captured output subresource");
        const auto &subresource = image._sub_resources.front();
        Require(subresource._data_size != 0u, "captured image contains no pixel data");
        const u64 pixel_count = static_cast<u64>(image._width) * image._height;
        f64 energy = 0.0;
        if (image._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT)
        {
            for (u32 y = 0u; y < image._height; ++y)
            {
                const auto *row = reinterpret_cast<const f32 *>(subresource._data + static_cast<u64>(y) * subresource._row_pitch);
                for (u32 x = 0u; x < image._width; ++x)
                {
                    if (halo_only)
                    {
                        const f32 dx = static_cast<f32>(x) - static_cast<f32>(image._width) * 0.5f;
                        const f32 dy = static_cast<f32>(y) - static_cast<f32>(image._height) * 0.5f;
                        const f32 radius_squared = dx * dx + dy * dy;
                        if (radius_squared < 16.0f || radius_squared > 3600.0f) continue;
                    }
                    energy += std::max(0.0f, row[x * 4u]) + std::max(0.0f, row[x * 4u + 1u]) + std::max(0.0f, row[x * 4u + 2u]);
                }
            }
        }
        else if (image._format == EALGFormat::kALGFormatR8G8B8A8_UNORM || image._format == EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB ||
                 image._format == EALGFormat::kALGFormatB8G8R8A8_UNORM || image._format == EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB)
        {
            for (u32 y = 0u; y < image._height; ++y)
            {
                const auto *row = subresource._data + static_cast<u64>(y) * subresource._row_pitch;
                for (u32 x = 0u; x < image._width; ++x)
                {
                    if (halo_only)
                    {
                        const f32 dx = static_cast<f32>(x) - static_cast<f32>(image._width) * 0.5f;
                        const f32 dy = static_cast<f32>(y) - static_cast<f32>(image._height) * 0.5f;
                        const f32 radius_squared = dx * dx + dy * dy;
                        if (radius_squared < 16.0f || radius_squared > 3600.0f) continue;
                    }
                    const auto *pixel = row + x * 4u;
                    energy += static_cast<f64>(pixel[0]) + pixel[1] + pixel[2];
                }
            }
        }
        else
            throw std::runtime_error("unsupported image format for VFX output energy oracle");
        Require(pixel_count != 0u, "captured output dimensions are zero");
        return energy;
    }

    struct MemoryPoint
    {
        EngineMemoryStatsSnapshot _snapshot;
        Vector<GpuResourceInventoryEntry> _gpu_resources;
    };

    struct PipelineRunSummary
    {
        u32 _draws = 0u;
        u64 _particles = 0u;
        f64 _bloom_on_energy = 0.0;
        f64 _bloom_off_energy = 0.0;
        f64 _bloom_on_halo = 0.0;
        f64 _bloom_off_halo = 0.0;
        f64 _taa_energy_delta = 0.0;
        f64 _finished_effect_time = 0.0;
    };

    MemoryPoint CaptureMemoryPoint()
    {
        MemoryPoint point;
        GraphicsContext::Get().WaitForGpu();
        GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());
        // max_entries == 0 requests the complete inventory; a bounded default page would make backing totals incomplete.
        auto inventory = MemoryDebugService::Get().CaptureEngineInventory(0u, 0u, true, 0u, false);
        point._snapshot = std::move(inventory._stats);
        point._gpu_resources = std::move(inventory._gpu_resources);
        const GpuResourceInventorySummary &gpu = point._snapshot._gpu_summary;
        Require(gpu._available && !gpu._truncated && gpu._pending_add_count == 0u &&
                    gpu._returned_count == gpu._total_count && gpu._returned_count == point._gpu_resources.size() &&
                    gpu._returned_count != 0u && gpu._total_logical_bytes != 0u && gpu._unique_native_backing_bytes != 0u,
                "GPU lifecycle capture requires a complete settled resource inventory");
        return point;
    }

    void WriteGpuInventorySection(std::ostream &file, const MemoryPoint &point)
    {
        const GpuResourceInventorySummary &gpu = point._snapshot._gpu_summary;
        file << std::format("{{\"summary\":{{\"alive\":{},\"retiring\":{},\"pending_add\":{},\"total\":{},\"returned\":{},"
                            "\"logical_bytes\":{},\"unique_backing_bytes\":{},\"placed_allocation_bytes\":{},\"truncated\":{}}},\"resources\":[",
                            gpu._alive_count, gpu._retiring_count, gpu._pending_add_count, gpu._total_count, gpu._returned_count,
                            gpu._total_logical_bytes, gpu._unique_native_backing_bytes, gpu._placed_allocation_bytes, gpu._truncated);
        for (size_t index = 0u; index < point._gpu_resources.size(); ++index)
        {
            if (index != 0u) file << ',';
            const GpuResourceInventoryEntry &entry = point._gpu_resources[index];
            file << std::format("{{\"handle_index\":{},\"handle_generation\":{},\"object_id\":{},\"native_resource_id\":{},"
                                "\"shared_backing_id\":{},\"name\":\"{}\",\"kind\":{},\"state\":{},\"ownership\":{},"
                                "\"logical_bytes\":{},\"native_allocation_known\":{},\"native_allocation_bytes\":{},"
                                "\"allocation_managed\":{},\"allocation_placed\":{},\"allocation_size\":{},\"heap_capacity\":{},"
                                "\"heap_class\":\"{}\",\"create_frame\":{},\"last_used_frame\":{},\"retire_fence\":{}}}",
                                entry._handle_index, entry._handle_generation, entry._object_id, entry._native_resource_id,
                                entry._shared_backing_id, EscapeJson(entry._name), static_cast<u32>(entry._kind),
                                static_cast<u32>(entry._state), static_cast<u32>(entry._ownership), entry._logical_bytes,
                                entry._native_allocation_bytes.has_value(), entry._native_allocation_bytes.value_or(0u),
                                entry._allocation._managed, entry._allocation._placed, entry._allocation._allocation_size,
                                entry._allocation._heap_capacity, EscapeJson(entry._allocation._heap_class), entry._create_frame,
                                entry._last_used_frame, entry._retire_fence);
        }
        file << "]}";
    }

    void WriteGpuInventoryReport(const fs::path &output, const MemoryPoint &before, const MemoryPoint &after,
                                 const Vector<MemoryPoint> &cycles)
    {
        std::ofstream file(output / "memory-gpu-inventory.json", std::ios::binary | std::ios::trunc);
        file << "{\"basis\":\"complete GpuResourceRegistry inventory; backing bytes deduplicate shared native backing\",\"before\":";
        WriteGpuInventorySection(file, before);
        file << ",\"cycles\":[";
        for (size_t index = 0u; index < cycles.size(); ++index)
        {
            if (index != 0u) file << ',';
            file << std::format("{{\"cycle\":{},\"inventory\":", index + 1u);
            WriteGpuInventorySection(file, cycles[index]);
            file << '}';
        }
        file << "],\"after\":";
        WriteGpuInventorySection(file, after);
        file << "}\n";
        Require(file.good(), "could not write complete GPU inventory evidence");
    }

    void WriteMemoryReport(const fs::path &output, const MemoryPoint &before, const MemoryPoint &after, const Vector<MemoryPoint> &cycles)
    {
        const auto &before_gpu = before._snapshot._gpu_summary;
        const auto &after_gpu = after._snapshot._gpu_summary;
        std::ofstream file(output / "memory-lifecycle.json", std::ios::binary | std::ios::trunc);
        file << std::format("{{\"basis\":\"complete GPU registry inventory; pool capacity is cache capacity, not logical live bytes\",\"before\":"
                            "{{\"gpu_alive\":{},\"gpu_retiring\":{},\"gpu_pending_add\":{},\"gpu_entries\":{},\"logical_bytes\":{},"
                            "\"backing_bytes\":{},\"placed_allocation_bytes\":{},\"allocator_active\":{}}},"
                            "\"after\":{{\"gpu_alive\":{},\"gpu_retiring\":{},\"gpu_pending_add\":{},\"gpu_entries\":{},\"logical_bytes\":{},"
                            "\"backing_bytes\":{},\"placed_allocation_bytes\":{},\"allocator_active\":{}}},"
                            "\"pool_entries_before\":{},\"pool_entries_after\":{}}}\n",
                            before_gpu._alive_count, before_gpu._retiring_count, before_gpu._pending_add_count, before_gpu._returned_count,
                            before_gpu._total_logical_bytes, before_gpu._unique_native_backing_bytes, before_gpu._placed_allocation_bytes,
                            before._snapshot._allocator._active_allocation_count.value_or(0u), after_gpu._alive_count, after_gpu._retiring_count,
                            after_gpu._pending_add_count, after_gpu._returned_count, after_gpu._total_logical_bytes,
                            after_gpu._unique_native_backing_bytes, after_gpu._placed_allocation_bytes,
                            after._snapshot._allocator._active_allocation_count.value_or(0u), before._snapshot._pools.size(), after._snapshot._pools.size());
        file.close();
        std::ofstream pools(output / "memory-pools.json", std::ios::binary | std::ios::trunc);
        const auto write_pools = [&](const Vector<MemoryPoolStats> &entries)
        {
            pools << '[';
            for (size_t index = 0u; index < entries.size(); ++index)
            {
                if (index != 0u) pools << ',';
                const auto &entry = entries[index];
                pools << std::format("{{\"name\":\"{}\",\"used_bytes\":{},\"capacity_bytes\":{},\"retired_bytes\":{},\"pending_fence\":{}}}",
                                     EscapeJson(entry._name), entry._used_bytes, entry._capacity_bytes, entry._retired_bytes, entry._fence_pending);
            }
            pools << ']';
        };
        pools << "{\"basis\":\"used_bytes is currently used pool storage; capacity_bytes is retained cache capacity, not live logical bytes\",\"before\":";
        write_pools(before._snapshot._pools);
        pools << ",\"after\":";
        write_pools(after._snapshot._pools);
        pools << ",\"cycles\":[";
        for (size_t index = 0u; index < cycles.size(); ++index)
        {
            if (index != 0u) pools << ',';
            const auto &snapshot = cycles[index]._snapshot;
            const auto &gpu = snapshot._gpu_summary;
            pools << std::format("{{\"cycle\":{},\"gpu_alive\":{},\"gpu_retiring\":{},\"gpu_pending_add\":{},\"gpu_entries\":{},"
                                 "\"logical_bytes\":{},\"backing_bytes\":{},\"placed_allocation_bytes\":{},\"allocator_active\":{},\"pools\":",
                                 index + 1u, gpu._alive_count, gpu._retiring_count, gpu._pending_add_count, gpu._returned_count,
                                 gpu._total_logical_bytes, gpu._unique_native_backing_bytes, gpu._placed_allocation_bytes,
                                 snapshot._allocator._active_allocation_count.value_or(0u));
            write_pools(snapshot._pools);
            pools << '}';
        }
        pools << "]}\n";
        Require(file.good(), "could not write memory lifecycle evidence");
        Require(pools.good(), "could not write per-pool lifecycle evidence");
        WriteGpuInventoryReport(output, before, after, cycles);
    }

    void WritePostCleanupMemoryReport(const fs::path &output, const MemoryPoint &point)
    {
        const auto &snapshot = point._snapshot;
        const auto &gpu = snapshot._gpu_summary;
        std::ofstream file(output / "memory-post-cleanup.json", std::ios::binary | std::ios::trunc);
        file << std::format("{{\"gpu_available\":{},\"gpu_alive\":{},\"gpu_retiring\":{},\"gpu_pending_add\":{},\"gpu_entries\":{},"
                            "\"logical_bytes\":{},\"backing_bytes\":{},\"placed_allocation_bytes\":{},"
                            "\"allocator_available\":{},\"allocator_active\":{},\"pools\":[",
                            gpu._available, gpu._alive_count, gpu._retiring_count, gpu._pending_add_count, gpu._returned_count,
                            gpu._total_logical_bytes, gpu._unique_native_backing_bytes, gpu._placed_allocation_bytes,
                            snapshot._allocator._available, snapshot._allocator._active_allocation_count.value_or(0u));
        for (size_t index = 0u; index < snapshot._pools.size(); ++index)
        {
            if (index != 0u) file << ',';
            const auto &pool = snapshot._pools[index];
            file << std::format("{{\"name\":\"{}\",\"used_bytes\":{},\"capacity_bytes\":{},"
                                "\"retired_bytes\":{},\"pending_fence\":{}}}",
                                EscapeJson(pool._name), pool._used_bytes, pool._capacity_bytes, pool._retired_bytes, pool._fence_pending);
        }
        file << "]}\n";
        Require(file.good(), "could not write post-cleanup memory evidence");
        std::ofstream inventory_file(output / "memory-gpu-post-cleanup.json", std::ios::binary | std::ios::trunc);
        WriteGpuInventorySection(inventory_file, point);
        inventory_file << '\n';
        Require(inventory_file.good(), "could not write post-cleanup complete GPU inventory");
    }

    void RenderOnly(RenderPipeline &pipeline)
    {
        pipeline.Render();
        GraphicsContext::Get().EndFrame();
        pipeline.FrameCleanup();
        GraphicsContext::Get().WaitForGpu();
    }

    void RenderCacheAgingFrame(RenderPipeline &pipeline)
    {
        pipeline.Render();
        GraphicsContext::Get().EndFrame();
        pipeline.FrameCleanup();
    }

    void AgeFrameResourceCaches(RenderPipeline &pipeline, Camera &authoring_camera, u32 frame_count)
    {
        Require(Camera::sMain == &authoring_camera && Camera::sCurrent == &authoring_camera,
                "frame-cache aging must use the authored scene camera");
        const u64 first_frame = GraphicsContext::Get().GetFrameCount();
        for (u32 frame = 0u; frame < frame_count; ++frame) RenderCacheAgingFrame(pipeline);
        GraphicsContext::Get().WaitForGpu();
        Require(GraphicsContext::Get().GetFrameCount() >= first_frame + frame_count &&
                    pipeline.GetRenderer() != nullptr && !pipeline.GetRenderer()->FrameViews().empty(),
                "frame-cache aging must submit every global frame through the active Renderer views");
    }

    void RestoreAuthoringCamera(Camera &camera)
    {
        // Rebind scene-owned animation/skinning data after retiring PIE, as the normal application update does.
        // A zero delta prepares the source scene without advancing effect time.
        SceneManagement::SceneMgr::Get().Tick(0.0f);
        Camera::sMain = &camera;
        Camera::sCurrent = &camera;
    }

    void RenderAndTick(RenderPipeline &pipeline, f32 delta_time = 1.0f / 60.0f)
    {
        SceneManagement::SceneMgr::Get().Tick(delta_time);
        RenderOnly(pipeline);
    }

    void WriteReport(const fs::path &output, StringView stage, StringView detail)
    {
        WriteText(output / "VfxPipelineSmoke-report.json",
                  std::format("{{\"status\":\"{}\",\"stage\":\"{}\",\"detail\":\"{}\"}}\n", EscapeJson(stage), EscapeJson(stage), EscapeJson(detail)));
    }
}// namespace

PipelineRunSummary RunPipelineCases(const fs::path &output)
{
    std::unique_ptr<RenderPipeline> pipeline;
    Camera secondary_camera;
    try
    {
        FixtureAssets assets = CreateFixtureAssets();
        auto scene = MakeRef<SceneManagement::Scene>("VfxPipelineSmoke");
        const ECS::Entity camera_entity = scene->AddObject("Main Camera");
        scene->GetRegister().GetComponent<ECS::TagComponent>(camera_entity)->_tag = "MainCamera";
        auto &camera = scene->GetRegister().AddComponent<ECS::CCamera>(camera_entity)._camera;
        camera.Near(0.1f);
        camera.Far(100.0f);
        camera._anti_aliasing = EAntiAliasing::kTAA;
        camera._is_scene_camera = false;
        camera.LookTo(Vector3f::kForward, Vector3f::kUp);
        scene->GetRegister().GetComponent<ECS::TransformComponent>(camera_entity)->SetLocalPosition(Vector3f(0.0f, 0.0f, -8.0f));
        auto &postprocess = scene->GetRegister().AddComponent<ECS::PostprocessVolumeComponent>(camera_entity);
        postprocess._is_global = true;
        postprocess._settings._bloom._enabled = true;
        postprocess._settings._bloom._intensity = 0.8f;
        postprocess._settings._tone_mapping._mode = EToneMappingMode::kNone;
        const ECS::Entity fountain_entity = AddEffect(*scene, "Fountain", AssetSystem::Get().GetAssetGuid(assets._fountain.get()), Vector3f(-1.0f, 0.0f, 0.0f));
        AddEffect(*scene, "Explosion", AssetSystem::Get().GetAssetGuid(assets._explosion.get()), Vector3f(0.0f, 0.0f, 0.0f));
        AddEffect(*scene, "Fire", AssetSystem::Get().GetAssetGuid(assets._fire.get()), Vector3f(1.0f, 0.0f, 0.0f));
        SaveScene(*scene);
        pipeline = std::make_unique<RenderPipeline>();
        RenderPipeline::Register(pipeline.get());
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
        SceneManagement::SceneMgr::Get().EnterPlayMode();
        Scene *runtime_scene = SceneManagement::SceneMgr::Get().ActiveScene();
        Require(runtime_scene != nullptr && runtime_scene != scene.get(), "play mode did not create a runtime scene clone");
        auto *system = runtime_scene->GetRegister().GetSystem<ECS::VfxSystem>();
        Require(system != nullptr, "runtime scene has no VfxSystem");
        const ECS::Entity runtime_fountain = runtime_scene->FindEntity(scene->GetEntityGuid(fountain_entity));
        Require(runtime_fountain != ECS::kInvalidEntity, "play-mode scene clone lost the fountain stable entity identity");
        const ECS::Entity runtime_camera_entity = runtime_scene->FindEntity(scene->GetEntityGuid(camera_entity));
        Require(runtime_camera_entity != ECS::kInvalidEntity, "play-mode scene clone lost the camera identity");
        auto *runtime_volume = runtime_scene->GetRegister().GetComponent<ECS::PostprocessVolumeComponent>(runtime_camera_entity);
        auto *runtime_camera_component = runtime_scene->GetRegister().GetComponent<ECS::CCamera>(runtime_camera_entity);
        Require(runtime_volume != nullptr && runtime_camera_component != nullptr, "runtime scene lost camera or postprocess component");
        runtime_camera_component->_camera._anti_aliasing = EAntiAliasing::kTAA;

        auto secondary_output = RenderTexture::Create(128u, 128u, "VfxPipelineSecondView", ERenderTargetFormat::kDefault, false, true);
        Require(secondary_output != nullptr, "could not allocate second camera render target");
        secondary_camera.Type(ECameraType::kOrthographic);
        secondary_camera.Size(5.0f);
        secondary_camera.Near(0.1f);
        secondary_camera.Far(100.0f);
        secondary_camera.LookTo(Vector3f::kForward, Vector3f::kUp);
        secondary_camera.Position(Vector3f(0.2f, 0.0f, -0.2f));
        secondary_camera.OutputSize(128u, 128u);
        secondary_camera._anti_aliasing = EAntiAliasing::kTAA;
        secondary_camera._is_scene_camera = false;
        pipeline->SetPreviewCamera(&secondary_camera, secondary_output.get());

        auto capture_output = RenderTexture::Create(128u, 128u, "VfxPipelineCaptureView", ERenderTargetFormat::kDefault, false, true);
        Require(capture_output != nullptr, "could not allocate third camera capture target");
        Camera capture_camera;
        capture_camera.Type(ECameraType::kOrthographic);
        capture_camera.Size(5.0f);
        capture_camera.Near(0.1f);
        capture_camera.Far(100.0f);
        capture_camera.Position(Vector3f(-0.2f, 0.0f, -0.2f));
        capture_camera.LookTo(Vector3f::kForward, Vector3f::kUp);
        capture_camera.OutputSize(128u, 128u);
        capture_camera.TargetTexture(capture_output.get());
        capture_camera._anti_aliasing = EAntiAliasing::kTAA;
        capture_camera._is_scene_camera = false;
        RenderRequest capture_request = MakeCameraRenderRequest();
        capture_request._enable_shadows = false;

        for (u32 warmup = 0u; warmup < 8u; ++warmup) RenderAndTick(*pipeline);
        SceneManagement::SceneMgr::Get().LateUpdate(1.0f / 60.0f, 0.0f);
        ECS::VfxRuntimeSnapshot runtime_before;
        String inspection_error;
        Require(system->Inspect(runtime_scene->GetRegister(), runtime_fountain, runtime_before, inspection_error), inspection_error);
        Require(runtime_before._available && !runtime_before._emitters.empty(), "VfxSystem did not simulate the authored fountain");
        const auto snapshots_before = system->RenderSnapshots();
        Require(snapshots_before != nullptr && !snapshots_before->empty(), "VfxSystem did not publish immutable renderer snapshots");
        const f64 simulation_time_before_render = runtime_before._simulation_time;
        const u64 primary_view_id = MakeRenderViewId(runtime_scene->ID(), runtime_camera_component->_camera.RuntimeId(), ERenderPurpose::kCamera);
        pipeline->GetRenderer()->SetDebugTexturePreviewRequest(primary_view_id, RenderResourceName::kCameraColorA, ~0u, "VfxRenderPass", 0u, 0u, true);
        const u64 capture_sequence = pipeline->SubmitCapture(*runtime_scene, capture_camera, capture_request);
        Require(capture_sequence != 0u, "Pipeline did not accept third camera capture request");
        RenderOnly(*pipeline);
        const auto snapshots_after = system->RenderSnapshots();
        Require(snapshots_after != nullptr && !snapshots_after->empty(), "VfxSystem snapshots disappeared during multi-view rendering");
        Require(pipeline->GetRenderer()->FrameViews().size() >= 2u, "Renderer did not prepare both camera views in the same pipeline frame");
        ECS::VfxRuntimeSnapshot runtime_after;
        Require(system->Inspect(runtime_scene->GetRegister(), runtime_fountain, runtime_after, inspection_error), inspection_error);
        const f64 simulation_time_after_render = runtime_after._simulation_time;
        Require(simulation_time_before_render == simulation_time_after_render, "rendering multiple views advanced simulation");
        const auto primary_diagnostics = dynamic_cast<VfxRenderFeature *>(pipeline->GetRenderer()->FindFeature("VfxRenderFeature"));
        Require(primary_diagnostics != nullptr, "real Renderer did not register VfxRenderFeature");
        const VfxRenderDiagnostics view_diagnostics = primary_diagnostics->Diagnostics();
        WriteText(output / "vfx-prepared-diagnostics.json",
                  std::format("{{\"view\":{},\"draws\":{},\"particles\":{},\"upload_bytes\":{},\"pending\":{},\"invalid\":{},\"missing\":{}}}",
                              view_diagnostics._view_id, view_diagnostics._draws, view_diagnostics._particles, view_diagnostics._upload_bytes,
                              view_diagnostics._pending_materials, view_diagnostics._invalid_materials, view_diagnostics._missing_resources));
        Require(view_diagnostics._draws > 0u && view_diagnostics._particles > 0u, "real pipeline VFX pass did not issue particle draws");
        CaptureResult primary_capture = Capture(pipeline->GetTarget(0u), output, "taa_bloom_primary");
        CaptureResult secondary_capture = Capture(secondary_output.get(), output, "taa_bloom_secondary");
        CaptureResult third_capture = Capture(capture_output.get(), output, "taa_bloom_capture_camera");
        Require(primary_capture._image != nullptr && secondary_capture._image != nullptr && third_capture._image != nullptr,
                "three-view output capture did not complete");
        auto debug_preview = pipeline->GetRenderer()->GetDebugTexturePreview();
        Require(debug_preview != nullptr, pipeline->GetRenderer()->GetDebugTexturePreviewStatus());
        CaptureResult pass_capture = Capture(debug_preview.get(), output, "vfx_render_pass_output");
        Require(pass_capture._image != nullptr && pass_capture._image->_format == EALGFormat::kALGFormatR32G32B32A32_FLOAT,
                "RenderGraph VfxRenderPass output capture is not linear RGBA32F");
        Require(ImageEnergy(*primary_capture._image) > 0.0 && ImageEnergy(*secondary_capture._image) > 0.0 &&
                    ImageEnergy(*third_capture._image) > 0.0 && ImageEnergy(*pass_capture._image) > 0.0,
                std::format("TAA camera or RenderGraph VFX pass empty: primary_energy={} pass_energy={} draws={} particles={}",
                            ImageEnergy(*primary_capture._image), ImageEnergy(*pass_capture._image), view_diagnostics._draws, view_diagnostics._particles));
        const f64 stable_primary_energy = ImageEnergy(*primary_capture._image);
        RenderOnly(*pipeline);
        const VfxRenderDiagnostics stable_diagnostics = primary_diagnostics->Diagnostics();
        Require(stable_diagnostics._view_id == view_diagnostics._view_id && stable_diagnostics._draws == view_diagnostics._draws &&
                        stable_diagnostics._particles == view_diagnostics._particles &&
                        stable_diagnostics._pending_materials == view_diagnostics._pending_materials,
                "TAA warmup changed stable per-view VFX draw/resource readiness diagnostics without a scene tick");
        CaptureResult stable_capture = Capture(pipeline->GetTarget(0u), output, "taa_stable_repeat_primary");
        Require(std::abs(ImageEnergy(*stable_capture._image) - stable_primary_energy) <= std::max(1.0, stable_primary_energy * 0.20),
                "TAA static-scene output energy changed beyond the 20% stability window");

        const f64 bloom_on_energy = ImageEnergy(*primary_capture._image);
        const f64 bloom_on_halo = ImageEnergy(*primary_capture._image, true);
        runtime_volume->_settings._bloom._enabled = false;
        RenderOnly(*pipeline);
        CaptureResult bloom_off_capture = Capture(pipeline->GetTarget(0u), output, "taa_bloom_off_primary");
        const f64 bloom_off_energy = ImageEnergy(*bloom_off_capture._image);
        const f64 bloom_off_halo = ImageEnergy(*bloom_off_capture._image, true);
        Require(bloom_on_energy > bloom_off_energy && bloom_on_halo > bloom_off_halo, "Bloom-on scene output or halo energy did not exceed Bloom-off output");

        {
            capture_camera._anti_aliasing = EAntiAliasing::kNone;
            RenderRequest preview_request = capture_request;
            preview_request._force_deferred_lit = true;
            preview_request._override_background = true;
            preview_request._background_color = Vector4f(0.0f, 0.0f, 0.0f, 1.0f);
            preview_request._override_exposure = true;
            preview_request._exposure_ev = -2.0f;
            Require(pipeline->SubmitCapture(*runtime_scene, capture_camera, preview_request) != 0u, "forced Lit reference capture rejected");
            RenderOnly(*pipeline);
            const CaptureResult forced_lit = Capture(capture_output.get(), output, "forced_lit_exposure_minus2");
            const f64 forced_lit_energy = ImageEnergy(*forced_lit._image);
            pipeline->GetRenderer()->SetShadingMode(EShadingMode::kWireframe);
            Require(pipeline->SubmitCapture(*runtime_scene, capture_camera, preview_request) != 0u, "forced Lit wireframe capture rejected");
            RenderOnly(*pipeline);
            const CaptureResult forced_wireframe = Capture(capture_output.get(), output, "forced_wireframe_exposure_minus2");
            const f64 forced_wireframe_energy = ImageEnergy(*forced_wireframe._image);
            pipeline->GetRenderer()->SetShadingMode(EShadingMode::kLit);
            Require(forced_lit_energy > 0.0 &&
                        std::abs(forced_lit_energy - forced_wireframe_energy) <= std::max(1.0e-4, forced_lit_energy * 0.001),
                    "forced Lit preview lost postprocess exposure when the global shading mode changed");
            preview_request._exposure_ev = 0.0f;
            Require(pipeline->SubmitCapture(*runtime_scene, capture_camera, preview_request) != 0u, "forced Lit exposure reference rejected");
            RenderOnly(*pipeline);
            const CaptureResult forced_no_exposure = Capture(capture_output.get(), output, "forced_lit_exposure_zero");
            const f64 forced_no_exposure_energy = ImageEnergy(*forced_no_exposure._image);
            Require(forced_no_exposure_energy > forced_lit_energy * 1.2, "fixed preview exposure did not change actual rendered pixels");
            WriteText(output / "vfx-forced-lit-policy.json",
                      std::format("{{\"status\":\"PASS\",\"lit_ev_minus2_energy\":{},\"wireframe_ev_minus2_energy\":{},\"lit_ev_zero_energy\":{}}}",
                                  forced_lit_energy, forced_wireframe_energy, forced_no_exposure_energy));
            capture_camera._anti_aliasing = EAntiAliasing::kTAA;
        }
        runtime_volume->_settings._bloom._enabled = true;

        SceneManagement::SceneMgr::Get().ExitPlayMode();
        SceneManagement::SceneMgr::Get().ReleaseRetiredRuntimeScene();
        RestoreAuthoringCamera(camera);
        pipeline->SetPreviewCamera(nullptr, nullptr);
        Require(!pipeline->HasPreviewCamera(), "lifecycle baseline must use the authored scene camera");
        AgeFrameResourceCaches(*pipeline, camera, 128u);
        const MemoryPoint memory_before_lifecycle = CaptureMemoryPoint();
        Vector<MemoryPoint> memory_cycles;
        for (u32 cycle = 0u; cycle < 3u; ++cycle)
        {
            SceneManagement::SceneMgr::Get().CloseTemporaryScene();
            SceneManagement::SceneMgr::Get().OpenTemporaryScene(scene);
            SceneManagement::SceneMgr::Get().EnterPlayMode();
            runtime_scene = SceneManagement::SceneMgr::Get().ActiveScene();
            Require(runtime_scene != nullptr && runtime_scene != scene.get(), "effect scene cycle did not create runtime scene ownership");
            pipeline->SetPreviewCamera(&secondary_camera, secondary_output.get());
            for (u32 frame = 0u; frame < 3u; ++frame) RenderAndTick(*pipeline);
            SceneManagement::SceneMgr::Get().ExitPlayMode();
            GraphicsContext::Get().WaitForGpu();
            SceneManagement::SceneMgr::Get().ReleaseRetiredRuntimeScene();
            RestoreAuthoringCamera(camera);
            pipeline->SetPreviewCamera(nullptr, nullptr);
            Require(!pipeline->HasPreviewCamera(), "post-PIE resource aging must restore the authored scene camera");
            AgeFrameResourceCaches(*pipeline, camera, 128u);
            memory_cycles.emplace_back(CaptureMemoryPoint());
        }
        auto *runtime_after_cycles = SceneManagement::SceneMgr::Get().ActiveScene();
        Require(runtime_after_cycles == scene.get(), "scene lifecycle cycles did not restore the saved scene");
        const ECS::Entity no_view_effect =
                AddEffect(*runtime_after_cycles, "NoViewCompletion", AssetSystem::Get().GetAssetGuid(assets._explosion.get()), Vector3f(2.0f, 0.0f, 0.0f));
        SceneManagement::SceneMgr::Get().EnterSimulateMode();
        for (u32 frame = 0u; frame < 120u; ++frame) SceneManagement::SceneMgr::Get().LateUpdate(1.0f / 60.0f, 0.0f);
        auto *edit_mode_vfx = runtime_after_cycles->GetRegister().GetSystem<ECS::VfxSystem>();
        Require(edit_mode_vfx != nullptr, "restored scene has no VfxSystem for zero-view lifecycle check");
        ECS::VfxRuntimeSnapshot no_view_snapshot;
        const ECS::Entity no_view_guid_entity = runtime_after_cycles->FindEntity(runtime_after_cycles->GetEntityGuid(no_view_effect));
        Require(edit_mode_vfx->Inspect(runtime_after_cycles->GetRegister(), no_view_guid_entity, no_view_snapshot, inspection_error), inspection_error);
        Require(no_view_snapshot._state == EVfxInstanceState::kFinished && no_view_snapshot._diagnostics._alive == 0u &&
                        no_view_snapshot._diagnostics._spawned > 0u && no_view_snapshot._diagnostics._tick > 0u,
                "no-view one-shot effect did not reach Finished with all spawned particles drained");
        SceneManagement::SceneMgr::Get().ExitSimulateMode();
        RestoreAuthoringCamera(camera);
        pipeline->SetPreviewCamera(nullptr, nullptr);
        AgeFrameResourceCaches(*pipeline, camera, 128u);
        const MemoryPoint memory_after_lifecycle = CaptureMemoryPoint();
        SceneManagement::SceneMgr::Get().CloseTemporaryScene();
        GraphicsContext::Get().WaitForGpu();
        WriteMemoryReport(output, memory_before_lifecycle, memory_after_lifecycle, memory_cycles);
        Require(memory_cycles.size() == 3u, "memory lifecycle did not collect all cycle samples");
        Require(memory_before_lifecycle._snapshot._gpu_summary._available && memory_after_lifecycle._snapshot._gpu_summary._available &&
                        memory_before_lifecycle._snapshot._allocator._available && memory_after_lifecycle._snapshot._allocator._available &&
                        !memory_before_lifecycle._snapshot._pools.empty() && !memory_after_lifecycle._snapshot._pools.empty(),
                "allocator, GPU registry, or pool telemetry was unavailable for lifecycle evidence");
        for (const MemoryPoint &sample: memory_cycles)
            Require(sample._snapshot._gpu_summary._available && !sample._snapshot._gpu_summary._truncated &&
                        sample._snapshot._gpu_summary._returned_count == sample._snapshot._gpu_summary._total_count &&
                        sample._gpu_resources.size() == sample._snapshot._gpu_summary._returned_count,
                    "each settled PIE sample must contain the full GPU resource inventory");
        const auto &second_cycle = memory_cycles[1]._snapshot._gpu_summary;
        const auto &third_cycle = memory_cycles[2]._snapshot._gpu_summary;
        Require(second_cycle._alive_count == third_cycle._alive_count &&
                    second_cycle._total_logical_bytes == third_cycle._total_logical_bytes &&
                    second_cycle._unique_native_backing_bytes == third_cycle._unique_native_backing_bytes &&
                    second_cycle._placed_allocation_bytes == third_cycle._placed_allocation_bytes,
                "second and third settled PIE exits must have identical live GPU resources, logical bytes, and native backing");
        const auto &cycle_plateau = third_cycle;
        Require(memory_after_lifecycle._snapshot._gpu_summary._alive_count <= cycle_plateau._alive_count &&
                        memory_after_lifecycle._snapshot._gpu_summary._total_logical_bytes <= cycle_plateau._total_logical_bytes &&
                        memory_after_lifecycle._snapshot._gpu_summary._unique_native_backing_bytes <= cycle_plateau._unique_native_backing_bytes &&
                        memory_after_lifecycle._snapshot._gpu_summary._placed_allocation_bytes <= cycle_plateau._placed_allocation_bytes,
                "GPU logical resources did not return to or below the post-scene-cycle plateau");
        GraphicsContext::Get().WaitForGpu();
        pipeline.reset();
        RenderPipeline::Register(nullptr);
        SceneManagement::SceneMgr::Get().ExitPlayMode();
        SceneManagement::SceneMgr::Get().CloseTemporaryScene();
        GraphicsContext::Get().WaitForGpu();
        UnregisterFixtureAsset("project://Scenes/VfxPipelineSmoke.almap");
        UnregisterFixtureAsset("project://Vfx/Fountain.alasset");
        UnregisterFixtureAsset("project://Vfx/Explosion.alasset");
        UnregisterFixtureAsset("project://Vfx/Fire.alasset");
        return PipelineRunSummary{view_diagnostics._draws,
                                  view_diagnostics._particles,
                                  bloom_on_energy,
                                  bloom_off_energy,
                                  bloom_on_halo,
                                  bloom_off_halo,
                                  std::abs(ImageEnergy(*stable_capture._image) - stable_primary_energy),
                                  no_view_snapshot._simulation_time};
    }
    catch (...)
    {
        auto &scene_manager = SceneManagement::SceneMgr::Get();
        if (scene_manager.IsPlaying() && RenderPipeline::Instance() != nullptr) scene_manager.ExitPlayMode();
        if (scene_manager.IsSimulating()) scene_manager.ExitSimulateMode();
        scene_manager.CloseTemporaryScene();
        pipeline.reset();
        RenderPipeline::Register(nullptr);
        GraphicsContext::Get().WaitForGpu();
        throw;
    }
}

int wmain(int argc, wchar_t **argv)
{
    TestLogScope log_scope;
    Application app;
    bool app_initialized = false;
    bool native_report_enabled = false;
    fs::path report_output;
    try
    {
        Require(argc == 3, "usage: VfxPipelineSmoke <fresh-output-directory> <engine-res-root>");
        const fs::path output = fs::absolute(argv[1]);
        report_output = output;
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(!fs::exists(output) || fs::is_empty(output), "VfxPipelineSmoke requires a fresh task artifact directory");
        fs::create_directories(output / "Engine");
        fs::create_directories(output / "project" / "Assets" / "Scenes");
        fs::create_directories(output / "project" / "Library" / "ShaderDDC");
        fs::create_directories(output / "Cache" / "ShaderDDC");
        WriteText(output / "project" / "Library" / "AssetDatabase.json", R"({"assets":[]})");
        WriteText(output / "project" / "Smoke.ailuproject", R"({"_file_version":1,"_project_name":"VFX Pipeline Smoke",)"
                                                            R"("_project_guid":"b731604e-3269-4674-962d-b85679f11234",)"
                                                            R"("_startup_scene":"Assets/Scenes/VfxPipelineSmoke.almap"})");
        WriteText(output / "Engine" / "assetdb.alasset", R"({"assets":[]})");
        WriteText(output / "EngineConfig.json",
                  R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,"MaxRenderObjectPerTask":512,"isMultiThreadRender":false,
                    "enable_graphics_job":false,"EnableCpuStateBatchedSubmission":true,"EnableIncrementalGraphicsBinding":true,
                    "_enable_d3d12_debug_layer":true,"_enable_rdc":false,"_enable_pix":false})");
        fs::current_path(output);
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

        const PipelineRunSummary summary = RunPipelineCases(output);
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        WritePostCleanupMemoryReport(output, CaptureMemoryPoint());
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
        const String report_detail = std::format(
                "pipeline_views=3;draws={};particles={};bloom_on_energy={};bloom_off_energy={};bloom_on_halo={};bloom_off_halo={};"
                "taa=enabled;taa_energy_delta={};pass_capture=linear_rgba32f;memory_cycles=3;finished_effect_time={};"
                "d3d12_errors=0;warnings={};native_messages={}",
                summary._draws, summary._particles, summary._bloom_on_energy, summary._bloom_off_energy, summary._bloom_on_halo, summary._bloom_off_halo,
                summary._taa_energy_delta, summary._finished_effect_time, warning_match[1].str(), native_messages.filename().string());
        WriteReport(output, "PASS", report_detail);
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "VfxPipelineSmoke BLOCKED: " << error.what() << '\n';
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
