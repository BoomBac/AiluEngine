#include "Render/Terrain/TerrainRenderStatus.h"
#include "Render/RenderingData.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Render/Camera.h"
#include "Render/Texture.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "Ext/stb/stb_image_write.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetRegistry.h"

#include "Assets/AssetEditor.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "RHI/DX12/D3DContext.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Shader.h"
#include "Render/Terrain/TerrainRenderer.h"
#include "Render/Renderer.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Terrain/TerrainInstanceQuery.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainLod.h"
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <d3d12sdklayers.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    using namespace Ailu::SceneManagement;
    namespace fs = std::filesystem;
    constexpr u32 kWidth = 576u, kHeight = 324u;
    Path s_output;
    std::atomic<u32> s_checks{0u};

    void Check(bool condition, const String &message)
    {
        if (!condition)
            throw std::runtime_error(message);
        ++s_checks;
        std::cout << "PASS " << message << '\n';
    }

    f32 Half(u16 bits)
    {
        const f32 sign = (bits & 0x8000u) ? -1.0f : 1.0f;
        const u32 exponent = (bits >> 10u) & 31u, mantissa = bits & 1023u;
        if (exponent == 31u)
            return std::numeric_limits<f32>::quiet_NaN();
        return sign * (exponent == 0u ? std::ldexp(static_cast<f32>(mantissa), -24) :
                       std::ldexp(1.0f + mantissa / 1024.0f, static_cast<i32>(exponent) - 15));
    }

    template<typename T> T Scalar(const u8 *bytes)
    {
        T value;
        std::memcpy(&value, bytes, sizeof(value));
        return value;
    }

    Vector4f Pixel(const ImageCaptureCpuImage &image, u32 x, u32 y)
    {
        const auto &sub = image._sub_resources.front();
        const auto *row = sub._data + static_cast<size_t>(y) * sub._row_pitch;
        switch (image._format)
        {
        case EALGFormat::kALGFormatR8G8B8A8_UNORM:
        case EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB:
            return Vector4f(row[x * 4u], row[x * 4u + 1u], row[x * 4u + 2u], row[x * 4u + 3u]) / 255.0f;
        case EALGFormat::kALGFormatR32_FLOAT:
        case EALGFormat::kALGFormatD32_FLOAT:
        case EALGFormat::kALGFormatR32_TYPELESS:
            return Vector4f(Scalar<f32>(row + x * 4u), 0, 0, 1);
        case EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT:
        {
            // The service compacts each captured plane to its native row size; plane zero stores float depth first.
            const u32 stride = sub._row_pitch / image._width;
            if (stride != 4u && stride != 8u)
                throw std::runtime_error("Unsupported depth-stencil capture footprint");
            return Vector4f(Scalar<f32>(row + x * stride), 0, 0, 1);
        }
        case EALGFormat::kALGFormatR32G32_FLOAT:
            return Vector4f(Scalar<f32>(row + x * 8u), Scalar<f32>(row + x * 8u + 4u), 0, 1);
        case EALGFormat::kALGFormatR16G16_FLOAT:
            return Vector4f(Half(Scalar<u16>(row + x * 4u)), Half(Scalar<u16>(row + x * 4u + 2u)), 0, 1);
        case EALGFormat::kALGFormatR16G16B16A16_FLOAT:
            return Vector4f(Half(Scalar<u16>(row + x * 8u)), Half(Scalar<u16>(row + x * 8u + 2u)),
                            Half(Scalar<u16>(row + x * 8u + 4u)), Half(Scalar<u16>(row + x * 8u + 6u)));
        case EALGFormat::kALGFormatR32G32B32A32_FLOAT:
            return Vector4f(Scalar<f32>(row + x * 16u), Scalar<f32>(row + x * 16u + 4u),
                            Scalar<f32>(row + x * 16u + 8u), Scalar<f32>(row + x * 16u + 12u));
        case EALGFormat::kALGFormatR11G11B10_FLOAT:
        {
            const u32 bits = Scalar<u32>(row + x * 4u);
            const auto expand = [](u32 value, u32 mantissa_bits)
            {
                const u32 exponent = value >> mantissa_bits, mantissa = value & ((1u << mantissa_bits) - 1u);
                return exponent == 0u ? std::ldexp(static_cast<f32>(mantissa), -14 - static_cast<i32>(mantissa_bits)) :
                       std::ldexp(1.0f + static_cast<f32>(mantissa) / (1u << mantissa_bits), static_cast<i32>(exponent) - 15);
            };
            return Vector4f(expand(bits & 2047u, 6u), expand((bits >> 11u) & 2047u, 6u), expand(bits >> 22u, 5u), 1);
        }
        default:
            throw std::runtime_error("Unsupported capture format " + std::to_string(static_cast<u32>(image._format)));
        }
    }

    f32 Linear(f32 srgb)
    {
        return srgb <= .04045f ? srgb / 12.92f : std::pow((srgb + .055f) / 1.055f, 2.4f);
    }

    struct TerrainCaptureFrame
    {
        String _name;
        u64 _frame = 0u, _view = 0u;
        Ref<Camera> _camera;
        Ref<Camera> _shadow_camera;
        bool _capture_shadow = false;
        u32 _shadow_slice = 0u;
        std::mutex _mutex;
        std::map<String, Ref<const ImageCaptureCpuImage>> _images;
        Vector<ImageCaptureSessionId> _sessions;
        u32 _expected_images = 0u;
    };

    CaptureGraphCompletion Capture(const Ref<TerrainCaptureFrame> &frame)
    {
        return [frame](RDG::RenderGraph &graph, RDG::RGHandle output, RenderPassContext &data)
        {
            frame->_frame = data._frame._frame_index;
            frame->_view = data._view._view_id;
            frame->_camera = MakeRef<Camera>(*data._view._camera);
            const bool camera = data._view._request._purpose == ERenderPurpose::kCamera;
            Vector<std::pair<String, RDG::RGHandle>> resources = {{"GBuffer1", data._rg_handles._gbuffers[1]},
                {"Depth", camera ? data._rg_handles._depth_tex : data._rg_handles._depth_target}, {"Final", output}};
            if (camera)
                resources.push_back({"Motion", data._rg_handles._motion_vector_tex});
            if (frame->_capture_shadow && data._rg_handles._main_light_shadow_map.IsValid() && data._view._shadow_set &&
                !data._view._shadow_set->_views.empty())
            {
                resources.push_back({"Shadow", data._rg_handles._main_light_shadow_map});
                const auto &directional = data._view._shadow_set->_directional;
                const u32 shadow_index = directional._view_begin + (directional._view_count ? directional._view_count - 1u : 0u);
                const auto &shadow = data._view._shadow_set->_views[shadow_index];
                frame->_shadow_camera = MakeRef<Camera>(shadow._camera);
                frame->_shadow_slice = shadow._target_slice;
            }
            for (const auto &[name, handle] : resources)
            {
                if (!handle.IsValid())
                    continue;
                ImageCaptureSequenceDesc sequence;
                sequence._output_directory = s_output.wstring();
                sequence._memory_sink = [frame, name](Ref<const ImageCaptureCpuImage> image, u64)
                {
                    std::lock_guard lock(frame->_mutex);
                    frame->_images[name] = std::move(image);
                };
                const auto session = ImageCaptureService::BeginSequence(sequence);
                Check(session != 0u, "memory capture session " + name);
                frame->_sessions.push_back(session);
                ++frame->_expected_images;
                graph.AddPass("TerrainAcceptance/" + name, {}, [handle](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(handle, EResourceUsage::kCopySrc);
                }, [handle, session, name, frame](RDG::RenderGraph &executing, CommandBuffer *command, const RenderPassContext &)
                {
                    ImageCaptureTextureDesc source;
                    source._debug_name = name;
                    source._all_sub_resources = false;
                    source._array_slice = name == "Shadow" ? frame->_shadow_slice : 0u;
                    source._has_explicit_restore_state = true;
                    source._restore_state = EResourceState::kCopySource;
                    Check(ImageCaptureService::TryCapture(session, *command, executing.Resolve<Texture>(handle), source), "graph capture " + name);
                });
            }
        };
    }

    void Save(const TerrainCaptureFrame &frame, const String &name, const ImageCaptureCpuImage &image)
    {
        Check(image._sub_resources.size() == 1u && image._width > 0u && image._height > 0u &&
              (name == "Shadow" || (image._width == kWidth && image._height == kHeight)), "capture dimensions and subresources");
        const auto &sub = image._sub_resources.front();
        const String stem = frame._name + "-" + name;
        std::ofstream raw(s_output / (stem + ".raw"), std::ios::binary);
        raw.write(reinterpret_cast<const char *>(sub._data), static_cast<std::streamsize>(sub._data_size));
        Check(raw.good(), "native capture bytes written");
        std::vector<u8> preview(static_cast<size_t>(image._width) * image._height * 4u);
        for (u32 y = 0u; y < image._height; ++y)
        {
            for (u32 x = 0u; x < image._width; ++x)
            {
                auto value = Pixel(image, x, y);
                if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z))
                    throw std::runtime_error("Non-finite capture pixel in " + name);
                if (name == "Depth" || name == "Shadow")
                    value = Vector4f(std::clamp(value.x * 1000.0f, 0.0f, 1.0f));
                else if (name == "Motion")
                    value = Vector4f(.5f + value.x * 20.0f, .5f + value.y * 20.0f, .5f, 1.0f);
                else
                {
                    for (u32 channel = 0u; channel < 3u; ++channel)
                    {
                        const f32 linear = std::max(value[channel], 0.0f);
                        const f32 mapped = name == "Final" ? linear / (1.0f + linear) : linear;
                        value[channel] = mapped <= .0031308f ? mapped * 12.92f : 1.055f * std::pow(mapped, 1.0f / 2.4f) - .055f;
                    }
                }
                const size_t offset = (static_cast<size_t>(y) * image._width + x) * 4u;
                for (u32 channel = 0u; channel < 3u; ++channel)
                    preview[offset + channel] = static_cast<u8>(std::clamp(value[channel], 0.0f, 1.0f) * 255.0f);
                preview[offset + 3u] = 255u;
            }
        }
        Check(stbi_write_png((s_output / (stem + ".png")).string().c_str(), image._width, image._height, 4,
                            preview.data(), image._width * 4u) != 0,
              "capture preview written");
        std::ofstream meta(s_output / (stem + ".json"));
        meta << "{\"engine_frame\":" << frame._frame << ",\"view_id\":" << frame._view << ",\"format\":" << static_cast<u32>(image._format)
             << ",\"width\":" << image._width << ",\"height\":" << image._height
             << ",\"row_pitch\":" << sub._row_pitch << ",\"bytes\":" << sub._data_size << "}\n";
    }

    void WaitAndSave(const Ref<TerrainCaptureFrame> &frame)
    {
        GraphicsContext::Get().WaitForGpu();
        // RenderPipeline owns frame reservations and slot rotation; capture completion only retires submitted command resources.
        RHICommandBufferPool::ReleaseCompletedTrackedResources();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (;;)
        {
            ImageCaptureService::Tick();
            {
                std::lock_guard lock(frame->_mutex);
                if (frame->_expected_images != 0u && frame->_images.size() == frame->_expected_images)
                    break;
            }
            for (const auto session : frame->_sessions)
            {
                const auto state = ImageCaptureService::GetStatus(session);
                Check(state._state != EImageCaptureState::kFailed && state._error.empty(), "capture completion remains valid");
            }
            if (std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error("Terrain capture timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        for (const auto &[name, image] : frame->_images)
            Save(*frame, name, *image);
        for (const auto session : frame->_sessions)
            ImageCaptureService::ReleaseMemorySession(session);
    }

    void Oracle(const TerrainCaptureFrame &frame, const Scene &scene)
    {
        Check(frame._images.contains("GBuffer1") && frame._images.contains("Depth") && frame._images.contains("Final"),
              "actual GBuffer, depth and final outputs were captured");
        const auto &depth = *frame._images.at("Depth");
        const auto &color = *frame._images.at("GBuffer1");
        constexpr std::array<std::array<f32, 3>, 4> kColors = {{{230, 40, 25}, {30, 210, 45}, {35, 70, 230}, {240, 210, 30}}};
        u32 expected_pixels = 0u, matched_depth = 0u, matched_color = 0u;
        std::array<u32, 4> layers{};
        f32 max_depth_error = 0.0f, max_color_error = 0.0f, max_motion = 0.0f;
        std::ofstream samples(s_output / (frame._name + "-oracle.csv"));
        samples << "x,y,world_x,world_y,world_z,expected_depth,actual_depth,color_error\n";
        for (u32 y = 10u; y < kHeight - 10u; y += 13u)
        {
            for (u32 x = 10u; x < kWidth - 10u; x += 13u)
            {
                const auto direction = frame._camera->ScreenToWorld({x + .5f, y + .5f});
                TerrainHit nearest;
                nearest._distance = std::numeric_limits<f32>::max();
                Ref<const TerrainAsset> selected;
                Vector3f translation;
                u32 index = 0u;
                for (const auto &terrain : scene.GetRegister().View<ECS::TerrainComponent>())
                {
                    const auto entity = scene.GetRegister().GetEntity<ECS::TerrainComponent>(index++);
                    Vector3f position;
                    const auto asset = terrain._terrain.Resolve();
                    if (!asset || !terrain._visible || !scene.IsEntityEnabled(entity) ||
                        !scene.GetRegister().IsComponentEnabled<ECS::TerrainComponent>(entity) || !ResolveTerrainTranslation(scene, entity, position))
                        continue;
                    TerrainHit hit;
                    if (RaycastTerrain(asset->GetData(), Ray(frame._camera->Position() - position, direction), 4000, hit) &&
                        hit._distance < nearest._distance)
                    {
                        nearest = hit;
                        translation = position;
                        selected = asset;
                    }
                }
                if (!selected)
                    continue;
                ++expected_pixels;
                const auto world = nearest._sample._position + translation;
                const Vector4f clip = TransformVector(frame._camera->GetViewProjNoJitter(), Vector4f(world, 1));
                const f32 expected_depth = clip.z / clip.w, actual_depth = Pixel(depth, x, y).x;
                const f32 depth_error = std::abs(expected_depth - actual_depth);
                max_depth_error = std::max(max_depth_error, depth_error);
                if (!std::isfinite(actual_depth) || depth_error > .00002f)
                    continue;
                ++matched_depth;
                Vector4f expected(0);
                for (u32 layer = 0u; layer < 4u; ++layer)
                {
                    for (u32 channel = 0u; channel < 3u; ++channel)
                        expected[channel] += nearest._sample._weights[layer] * Linear(kColors[layer][channel] / 255.0f);
                    expected.w += nearest._sample._weights[layer] * (.2f + .2f * layer);
                    if (nearest._sample._weights[layer] > .99f)
                        ++layers[layer];
                }
                const auto actual = Pixel(color, x, y);
                f32 color_error = 0.0f;
                for (u32 channel = 0u; channel < 4u; ++channel)
                    color_error = std::max(color_error, std::abs(expected[channel] - actual[channel]));
                max_color_error = std::max(max_color_error, color_error);
                if (color_error <= .065f)
                    ++matched_color;
                if (frame._images.contains("Motion"))
                {
                    const auto motion = Pixel(*frame._images.at("Motion"), x, y);
                    Check(std::isfinite(motion.x) && std::isfinite(motion.y), "terrain motion is finite at an actual terrain pixel");
                    max_motion = std::max({max_motion, std::abs(motion.x), std::abs(motion.y)});
                }
                samples << x << ',' << y << ',' << world.x << ',' << world.y << ',' << world.z << ',' << expected_depth << ',' << actual_depth
                        << ',' << color_error << '\n';
            }
        }
        Check(expected_pixels >= 80u && matched_depth >= expected_pixels * .94f, "at least 94% of independent terrain rays match raster depth");
        Check(matched_color >= matched_depth * .94f, "at least 94% of terrain pixels match four-layer linear albedo and roughness");
        Check(*std::min_element(layers.begin(), layers.end()) >= 2u, "each of the four authored material layers is measured");
        Check(max_motion < .01f, "stationary terrain/camera motion remains bounded");
        std::ofstream metric(s_output / (frame._name + "-analysis.json"));
        metric << "{\"expected_pixels\":" << expected_pixels << ",\"matched_depth\":" << matched_depth << ",\"matched_color\":" << matched_color
               << ",\"max_depth_error\":" << max_depth_error << ",\"max_color_error\":" << max_color_error << ",\"max_motion\":" << max_motion << "}\n";
    }

    void ShadowOracle(const TerrainCaptureFrame &frame, const Scene &scene)
    {
        Check(frame._shadow_camera && frame._images.contains("Shadow"), "actual directional shadow slice and its independent camera captured");
        const auto &image = *frame._images.at("Shadow");
        const auto inverse = MatrixInverse(frame._shadow_camera->GetViewProjNoJitter());
        u32 expected_pixels = 0u, matching_pixels = 0u, matching_offscreen = 0u;
        std::ofstream oracle(s_output / (frame._name + "-shadow-oracle.csv"));
        oracle << "x,y,expected_depth,actual_depth,outside_consumer_frustum\n";
        for (u32 y = image._height / 32u; y < image._height; y += std::max(1u, image._height / 32u))
        {
            for (u32 x = image._width / 32u; x < image._width; x += std::max(1u, image._width / 32u))
            {
                const f32 ndc_x = 2.0f * (x + .5f) / image._width - 1.0f, ndc_y = 1.0f - 2.0f * (y + .5f) / image._height;
                auto near_point = TransformVector(inverse, Vector4f(ndc_x, ndc_y, kZNear, 1));
                auto far_point = TransformVector(inverse, Vector4f(ndc_x, ndc_y, kZFar, 1));
                near_point /= near_point.w;
                far_point /= far_point.w;
                const auto direction = Normalize(far_point.xyz - near_point.xyz);
                TerrainHit nearest;
                nearest._distance = std::numeric_limits<f32>::max();
                Vector3f translation;
                u32 index = 0u;
                for (const auto &component : scene.GetRegister().View<ECS::TerrainComponent>())
                {
                    const auto entity = scene.GetRegister().GetEntity<ECS::TerrainComponent>(index++);
                    const auto asset = component._terrain.Resolve();
                    Vector3f position;
                    if (!asset || !component._cast_shadow || !component._visible || !scene.IsEntityEnabled(entity) ||
                        !ResolveTerrainTranslation(scene, entity, position))
                        continue;
                    TerrainHit hit;
                    if (RaycastTerrain(asset->GetData(), Ray(near_point.xyz - position, direction), 5000, hit) && hit._distance < nearest._distance)
                    {
                        nearest = hit;
                        translation = position;
                    }
                }
                if (nearest._distance == std::numeric_limits<f32>::max())
                    continue;
                const auto world = nearest._sample._position + translation;
                const auto clip = TransformVector(frame._shadow_camera->GetViewProjNoJitter(), Vector4f(world, 1));
                const f32 expected = clip.z / clip.w;
                if (expected < 0.0f || expected > 1.0f)
                    continue;
                ++expected_pixels;
                const f32 actual = Pixel(image, x, y).x;
                const auto consumer = TransformVector(frame._camera->GetViewProjNoJitter(), Vector4f(world, 1));
                const bool offscreen = consumer.w <= 0 || std::abs(consumer.x / consumer.w) > 1 || std::abs(consumer.y / consumer.w) > 1;
                if (std::isfinite(actual) && std::abs(actual - expected) < .0003f)
                {
                    ++matching_pixels;
                    if (offscreen)
                        ++matching_offscreen;
                }
                oracle << x << ',' << y << ',' << expected << ',' << actual << ',' << offscreen << '\n';
            }
        }
        Check(expected_pixels > 20u && matching_pixels > expected_pixels * .90f, "actual shadow depths match canonical Terrain in the independent light view");
        Check(matching_offscreen > 2u, "Terrain outside the consumer frustum still appears in real directional shadow depth");
        std::ofstream metric(s_output / (frame._name + "-shadow-analysis.json"));
        metric << "{\"shadow_slice\":" << frame._shadow_slice << ",\"expected\":" << expected_pixels << ",\"matching\":" << matching_pixels
               << ",\"matching_offscreen\":" << matching_offscreen << "}\n";
    }

    void MotionOracle(const TerrainCaptureFrame &frame, const Scene &scene, ECS::Entity entity, const Vector3f &translation_delta)
    {
        const auto *component = scene.GetRegister().GetComponent<ECS::TerrainComponent>(entity);
        const auto asset = component->_terrain.Resolve();
        Vector3f translation;
        Check(asset && ResolveTerrainTranslation(scene, entity, translation), "motion oracle resolves actual Terrain translation");
        const auto &depth = *frame._images.at("Depth"), &motion = *frame._images.at("Motion");
        u32 samples = 0u, matching = 0u, nonzero = 0u;
        f32 max_error = 0.0f;
        std::ofstream csv(s_output / (frame._name + "-motion-oracle.csv"));
        csv << "x,y,expected_x,expected_y,actual_x,actual_y,error\n";
        for (u32 y = 12u; y < kHeight - 12u; y += 11u)
        {
            for (u32 x = 12u; x < kWidth - 12u; x += 11u)
            {
                TerrainHit hit;
                const auto direction = frame._camera->ScreenToWorld({x + .5f, y + .5f});
                if (!RaycastTerrain(asset->GetData(), Ray(frame._camera->Position() - translation, direction), 4000, hit))
                    continue;
                const auto world = hit._sample._position + translation;
                auto current = TransformVector(frame._camera->GetViewProjNoJitter(), Vector4f(world, 1));
                auto previous = TransformVector(frame._camera->GetPrevViewProj(), Vector4f(world - translation_delta, 1));
                current /= current.w;
                previous /= previous.w;
                if (std::abs(Pixel(depth, x, y).x - current.z) > .000002f)
                    continue; // An ordinary Mesh may be in front of this canonical Terrain hit.
                const Vector2f expected((current.x - previous.x) * .5f, (previous.y - current.y) * .5f);
                const auto actual = Pixel(motion, x, y);
                const f32 error = std::max(std::abs(actual.x - expected.x), std::abs(actual.y - expected.y));
                ++samples;
                nonzero += std::max(std::abs(expected.x), std::abs(expected.y)) > .00001f;
                matching += std::isfinite(error) && error <= .00005f;
                max_error = std::max(max_error, error);
                csv << x << ',' << y << ',' << expected.x << ',' << expected.y << ',' << actual.x << ',' << actual.y << ',' << error << '\n';
            }
        }
        Check(samples >= 40u && nonzero >= 40u && matching >= samples * .95f,
              "nonzero Terrain motion matches actual previous camera and instance transform at 95% of visible samples");
        std::ofstream(s_output / (frame._name + "-motion-analysis.json")) << "{\"samples\":" << samples << ",\"matching\":" << matching
            << ",\"nonzero\":" << nonzero << ",\"max_error\":" << max_error << "}\n";
    }

    void SeamOracle(const TerrainCaptureFrame &production, const TerrainCaptureFrame &finest)
    {
        const auto &actual = *production._images.at("Depth"), &reference = *finest._images.at("Depth");
        u32 interior = 0u, holes = 0u, matching = 0u;
        f32 max_error = 0.0f;
        for (u32 y = 3u; y < kHeight - 3u; ++y)
        {
            for (u32 x = 3u; x < kWidth - 3u; ++x)
            {
                bool covered = true;
                for (i32 dy = -2; dy <= 2; ++dy)
                {
                    for (i32 dx = -2; dx <= 2; ++dx)
                        covered &= std::abs(Pixel(reference, x + dx, y + dy).x - kZFar) > 1e-7f;
                }
                if (!covered)
                    continue;
                ++interior;
                const f32 depth = Pixel(actual, x, y).x, error = std::abs(depth - Pixel(reference, x, y).x);
                holes += std::abs(depth - kZFar) <= 1e-7f;
                matching += error <= .00002f;
                max_error = std::max(max_error, error);
            }
        }
        Check(interior > 1000u && holes == 0u && matching >= interior * .99f,
              "production LOD has no interior depth holes and matches finest reference at 99% of measured pixels");
        std::ofstream(s_output / "lod-seam-analysis.json") << "{\"interior\":" << interior << ",\"holes\":" << holes
            << ",\"matching\":" << matching << ",\"max_depth_error\":" << max_error << "}\n";
    }

    struct NativeObserver
    {
        std::atomic<u32> _errors{0u}, _warnings{0u};
        Microsoft::WRL::ComPtr<ID3D12InfoQueue1> _queue;
        Microsoft::WRL::ComPtr<ID3D12InfoQueue> _poll_queue;
        DWORD _cookie = 0u;
        bool _registered = false;
        static void CALLBACK Message(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID, LPCSTR, void *context)
        {
            auto &state = *static_cast<NativeObserver *>(context);
            if (severity <= D3D12_MESSAGE_SEVERITY_ERROR)
                ++state._errors;
            if (severity == D3D12_MESSAGE_SEVERITY_WARNING)
                ++state._warnings;
        }
        void Start()
        {
            auto *device = static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get()).GetDevice();
            if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&_queue))))
            {
                Check(SUCCEEDED(_queue->RegisterMessageCallback(Message, D3D12_MESSAGE_CALLBACK_IGNORE_FILTERS, this, &_cookie)),
                      "native error observer");
                _registered = true;
            }
            else
            {
                Check(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&_poll_queue))),
                      "read-only InfoQueue polling fallback is available");
            }
        }
        void Stop()
        {
            if (_registered)
                _queue->UnregisterMessageCallback(_cookie);
            _registered = false;
            _queue.Reset();
            _poll_queue.Reset();
        }
        ~NativeObserver() { Stop(); }
    };

    class CapturePipeline final : public RenderPipeline
    {
        void Setup() override
        {
            RenderPipeline::Setup();
            _cameras.clear(); // Explicit capture requests below exercise the same production renderer, with independent view outputs.
        }
    };

    class CaptureApplication final : public Application
    {
    public:
        using Application::LogicLoop;
    };
}

int main(int argc, char **argv)
{
    using namespace Ailu;
    using namespace Ailu::Render;
    using namespace Ailu::SceneManagement;
    if (argc != 4 && !(argc == 5 && StringView(argv[4]) == "--m3-authoring"))
    {
        std::cerr << "usage: TerrainRenderSmoke <fresh-F-output> <TerrainFixtureTool-project-file> <repo-root>\n";
        return 2;
    }
    const bool m3_authoring = argc == 5;
    s_output = fs::absolute(argv[1]).lexically_normal();
    const auto project = fs::absolute(argv[2]).lexically_normal(), repo = fs::absolute(argv[3]).lexically_normal();
    if (!s_output.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(s_output))
        return 2;
    fs::create_directories(s_output);
    fs::current_path(s_output);
    std::cout << std::unitbuf;
    LogMgr::Init();
    CaptureApplication application;
    NativeObserver native;
    bool initialized = false;
    String failure;
    try
    {
        std::ofstream config(s_output / "EngineConfig.json");
        config << R"json({"None":0,"Default":1,"ShadowCaster":65536,"All":4294967295,"isMultiThreadRender":true,"enable_graphics_job":true,
                         "_enable_d3d12_debug_layer":true,"_enable_async_pso_compilation":true,"_enable_rdc":false,"_enable_pix":false})json";
        config.close();
        _putenv_s("AILU_D3D12_VALIDATION_REPORT", (s_output / "NativeValidation.json").string().c_str());
        Application::SetAppCachePath((s_output / "Cache").wstring());
        Application::SetEngineConfigPath((s_output / "EngineConfig.json").wstring());
        Microsoft::WRL::ComPtr<ID3D12Debug1> debug;
        Check(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))), "DX12 debug-layer interface");
        debug->EnableDebugLayer();
        ApplicationDesc desc;
        desc._window_width = desc._gameview_width = kWidth;
        desc._window_height = desc._gameview_height = kHeight;
        ApplicationInitContext init;
        init._project_file_path = project.wstring();
        init._runtime_engine_root = (repo / "Engine/Res").wstring();
        init._graphics_mode = EApplicationGraphicsMode::kOffscreen;
        init._batch = true;
        init._enable_audio = false;
        init._fixed_delta_seconds = 1.0f / 60.0f;
        Check(application.Initialize(desc, init) == 0, "production offscreen Application initializes");
        initialized = true;
        native.Start();
        {
            CapturePipeline pipeline;
            RenderPipeline::Register(&pipeline);
            Check(!AssetSystem::Get().GetHandle<Shader>(Guid(kTerrainShaderGuid)).ResolveMutableSnapshot(), "non-terrain Renderer construction does not hydrate the optional Terrain shader");
            auto scene = SceneMgr::Get().OpenScene("project://Scenes/Main.almap");
            Check(scene != nullptr, "real fixture Main scene opens");
            Camera main(16.0f / 9.0f, .1f, 4000), secondary(16.0f / 9.0f, .1f, 4000), probe(16.0f / 9.0f, .1f, 4000);
            main.Position({512, 350, -380});
            main.SetLocalViewAxes({0, -.35f, 1}, {0, 1, 0});
            secondary.Position({1612, 320, -300});
            secondary.SetLocalViewAxes({0, -.35f, 1}, {0, 1, 0});
            probe.Position({512, 650, 512});
            probe.SetLocalViewAxes({0, -1, 0}, {0, 0, 1});
            std::array<Camera *, 3> cameras = {&main, &secondary, &probe};
            std::array<Ref<RenderTexture>, 3> targets;
            for (u32 index = 0u; index < cameras.size(); ++index)
            {
                targets[index] = RenderTexture::Create(kWidth, kHeight, "TerrainAcceptanceView" + std::to_string(index), ERenderTargetFormat::kDefaultHDR);
                cameras[index]->OutputSize(kWidth, kHeight);
                cameras[index]->TargetTexture(targets[index].get());
                cameras[index]->SetLens(55, 16.0f / 9.0f, .1f, 4000);
                cameras[index]->RecalculateMatrix(true);
                cameras[index]->_anti_aliasing = EAntiAliasing::kNone;
            }
            application.SetMultiThreadRendering(true);
            struct StopBeforeResources
            {
                Application &_application;
                ~StopBeforeResources()
                {
                    _application.SetMultiThreadRendering(false);
                    RenderPipeline::Register(nullptr);
                }
            } stop_before_resources{application};
            const auto submit = [&](u32 index, const Ref<TerrainCaptureFrame> &frame)
            {
                cameras[index]->PrepareRenderFrame(GraphicsContext::Get().GetFrameCount(), pipeline.GetRenderer()->GetTextureMipBias());
                const auto request = index == 2u ? MakeReflectionProbeRenderRequest(1500) : MakeCameraRenderRequest();
                Check(pipeline.SubmitCapture(*scene, *cameras[index], request, frame ? Capture(frame) : CaptureGraphCompletion{}) != 0u,
                      "production view request is queued");
            };
            const auto finish_frame = [&]
            {
                application.LogicLoop();
                application.WaitForRender();
                pipeline.SetRenderThreadFramePending(false);
            };
            for (u32 warmup = 0u; warmup < 24u; ++warmup)
            {
                for (u32 index = 0u; index < cameras.size(); ++index)
                    submit(index, nullptr);
                finish_frame();
            }
            std::array<u64, 3> previous_frame{}, view_ids{};
            for (u32 frame_index = 0u; frame_index < 3u; ++frame_index)
            {
                std::array<Ref<TerrainCaptureFrame>, 3> frames;
                for (u32 index = 0u; index < cameras.size(); ++index)
                {
                    frames[index] = MakeRef<TerrainCaptureFrame>();
                    frames[index]->_name = "view" + std::to_string(index) + "-frame" + std::to_string(frame_index);
                    submit(index, frames[index]);
                }
                finish_frame();
                for (u32 index = 0u; index < cameras.size(); ++index)
                {
                    WaitAndSave(frames[index]);
                    Oracle(*frames[index], *scene);
                    if (frame_index != 0u)
                        Check(frames[index]->_frame == previous_frame[index] + 1u, "capture engine frames are consecutive");
                    previous_frame[index] = frames[index]->_frame;
                    view_ids[index] = frames[index]->_view;
                }
            }
            Check(view_ids[0] != view_ids[1] && view_ids[1] != view_ids[2] && view_ids[0] != view_ids[2],
                  "main/secondary/probe have independent view identities");
            const auto statuses = pipeline.GetRenderer()->GetTerrainRuntimeStatuses();
            Check(statuses.size() >= 2u, "renderer reports both actual Terrain instances");
            std::ofstream status_file(s_output / "runtime-status.csv");
            status_file << "entity,asset_revision,uploaded,ready,recorded,view,patches,shadow_patches,collision_revision,collision_epoch\n";
            for (const auto &status : statuses)
            {
                Check(status._state == ETerrainDerivedState::kReady && status._ready_revision == status._asset_revision &&
                      status._recorded_revision == status._asset_revision, "actual upload/ready/recorded Terrain revisions agree");
                TerrainPhysicsStatus physics;
                auto *system = scene->GetRegister().GetSystem<ECS::Physics3DSystem>();
                Check(system && system->ReadTerrainStatus(status._entity_identity, physics) && physics._state == ETerrainDerivedState::kReady,
                      "matching Terrain collision has actually applied");
                status_file << status._entity_identity << ',' << status._asset_revision << ',' << status._uploaded_revision << ',' << status._ready_revision
                            << ',' << status._recorded_revision << ',' << status._recorded_view_id << ',' << status._visible_patches
                            << ',' << status._shadow_patches
                            << ',' << physics._applied_revision << ',' << physics._applied_epoch << '\n';
            }
            const auto settle = [&]
            {
                for (u32 frame = 0u; frame < 8u; ++frame)
                {
                    for (u32 index = 0u; index < cameras.size(); ++index)
                        submit(index, nullptr);
                    finish_frame();
                }
            };
            const auto phase = [&](const String &label, bool numeric, bool shadow = false)
            {
                settle();
                auto captured = MakeRef<TerrainCaptureFrame>();
                captured->_name = label;
                captured->_capture_shadow = shadow;
                submit(0u, captured);
                submit(1u, nullptr);
                submit(2u, nullptr);
                finish_frame();
                WaitAndSave(captured);
                if (numeric)
                    Oracle(*captured, *scene);
                return captured;
            };
            const auto first_entity = scene->GetRegister().GetEntity<ECS::TerrainComponent>(0u);
            const auto asset_ref = scene->GetRegister().GetComponent<ECS::TerrainComponent>(first_entity)->_terrain;
            const auto previous_asset = asset_ref.Resolve();
            const auto record = AssetSystem::Get().Database().Find(asset_ref.GetGuid());
            Check(previous_asset && record.has_value(), "lifecycle test uses an actual registered Terrain instance");
            if (m3_authoring)
            {
                auto *feature = dynamic_cast<TerrainRenderer *>(pipeline.GetRenderer()->FindFeature("Terrain"));
                Check(feature != nullptr, "M3 uses production Terrain feature");
                feature->SetFixedLodDebug(0);
                const auto before_frame = phase("m3-before", true);
                auto *physics = scene->GetRegister().GetSystem<ECS::Physics3DSystem>();
                TerrainPhysicsStatus before_physics;
                Check(physics && physics->ReadTerrainStatus(first_entity, before_physics), "M3 reads actual initial collision revision");
                TerrainOperation operation;
                operation._id = Guid::Generate();
                operation._kind = ETerrainOperation::kAddHeight;
                operation._height = 4.0f;
                operation._region._kind = ETerrainRegion::kCircle;
                const auto &source = previous_asset->GetData();
                const u64 original_source_hash = TerrainContentHash(source);
                u64 source_hash = original_source_hash;
                const Vector2f spacing = {source._size.x / (source._height_resolution.x - 1u), source._size.y / (source._height_resolution.y - 1u)};
                operation._region._center = {128.0f * spacing.x, 128.0f * spacing.y};
                operation._region._radius = 12.0f * std::min(spacing.x, spacing.y);
                TerrainData preview;
                TerrainEditResult edit;
                String error;
                Check(ApplyTerrainOperations(source, std::span(&operation, 1u), preview, edit, &error) && edit.Changed(), "M3 private CPU brush candidate");
                Check(edit._affected_tiles.size() == 4u, "M3 edit crosses the shared source corner of four tiles");
                const auto preview_frame = phase("m3-private-preview", false);
                TerrainPhysicsStatus preview_physics;
                Check(physics->ReadTerrainStatus(first_entity, preview_physics) && preview_physics._applied_revision == before_physics._applied_revision &&
                      preview_physics._applied_epoch == before_physics._applied_epoch, "M3 private preview leaves collision revision/epoch untouched");
                Check(asset_ref.Resolve() == previous_asset, "M3 private preview leaves published source snapshot unchanged");
                const auto publish = [&](TerrainData data)
                {
                    const u64 target_content_hash = TerrainContentHash(data);
                    const u64 from_revision = AssetSystem::Get().GetAssetRegistry().FindHandle(asset_ref.GetGuid()).GetRevision();
                    auto change_set = std::make_shared<TerrainPublishedChangeSet>();
                    change_set->_from_snapshot_revision = from_revision;
                    change_set->_to_snapshot_revision = from_revision + 1u;
                    change_set->_source_content_hash = source_hash;
                    change_set->_target_content_hash = target_content_hash;
                    change_set->_dirty_height_blocks = edit._dirty_height_blocks;
                    change_set->_dirty_weight_blocks = edit._dirty_weight_blocks;
                    auto object = MakeRef<TerrainAsset>("M3 authored immutable candidate");
                    Check(object->SetData(std::move(data), &error, {}, change_set), "M3 seals validated independent candidate");
                    AssetEditPublication publication;
                    auto &resources = AssetSystem::Get();
                    const u64 edit_revision = resources.Authoring().EditState(asset_ref.GetGuid())._revision;
                    Check(resources.Authoring().PublishEditedAsset(asset_ref.GetGuid(), object, edit_revision,
                          resources.GetAssetRegistry().FindHandle(asset_ref.GetGuid()).GetRevision(), error, {}, &publication), "M3 normal AssetEditor publishes once");
                    source_hash = target_content_hash;
                    return publication._snapshot_revision;
                };
                const auto first_revision = publish(preview);
                phase("m3-after-first-publication", true);
                const auto first_derived = pipeline.GetRenderer()->GetTerrainRuntimeStatuses();
                for (const auto &status : first_derived)
                {
                    if (status._asset_guid == asset_ref.GetGuid())
                    {
                        Check(status._incremental_updates == 1u && status._height_region_uploads > 0u &&
                              status._weight_region_uploads == 0u && status._texture_generations == 1u,
                              "M4 height-only publication updates existing height texture regions");
                        TerrainPhysicsStatus first_applied;
                        Check(physics->ReadTerrainStatus(status._entity_identity, first_applied) &&
                              first_applied._applied_revision == first_revision && first_applied._tiles._rebuilt_tiles == 4u,
                              "first incremental publication applies only its four affected collision tiles");
                    }
                }
                operation._id = Guid::Generate();
                operation._region._center = {384.0f * spacing.x, 384.0f * spacing.y};
                TerrainData skipped;
                Check(ApplyTerrainOperations(preview, std::span(&operation, 1u), skipped, edit, &error),
                      "M3 next edit before consumers observe first revision");
                const auto final_revision = publish(skipped);
                Check(final_revision > first_revision && first_revision > before_physics._applied_revision,
                      "M3 consecutive CPU publication revisions are monotonic");
                const auto committed_frame = phase("m4-after-sequential-height-publications", true);
                const auto derived = pipeline.GetRenderer()->GetTerrainRuntimeStatuses();
                u32 shared_instances = 0u;
                for (const auto &status : derived)
                {
                    if (status._asset_guid != asset_ref.GetGuid())
                        continue;
                    ++shared_instances;
                    Check(status._asset_revision == final_revision && status._uploaded_revision == final_revision &&
                          status._ready_revision == final_revision && status._recorded_revision == final_revision &&
                          status._state == ETerrainDerivedState::kReady,
                          "M3 each shared instance records the latest GPU revision after sequential publications");
                    Check(status._incremental_updates == 2u && status._weight_region_uploads == 0u && status._texture_generations == 1u,
                          "M4 consecutive height revisions reuse one texture generation without weight copies");
                    TerrainPhysicsStatus applied;
                    Check(physics->ReadTerrainStatus(status._entity_identity, applied) && applied._applied_revision == final_revision &&
                          applied._applied_epoch == applied._instance_epoch && applied._state == ETerrainDerivedState::kReady,
                          "M3 each shared instance actually applies latest collision revision/epoch");
                    Check(applied._tiles._rebuilt_tiles == 4u && applied._tiles._reused_tiles == applied._tiles._tile_count - 4u,
                          "second publication rebuilds only its four affected collision tiles");
                }
                Check(shared_instances >= 2u, "M3 shared asset updates more than one instance");
                u32 changed_depth = 0u, preview_differences = 0u;
                for (u32 y = 0u; y < kHeight; ++y)
                {
                    for (u32 x = 0u; x < kWidth; ++x)
                    {
                        const f32 before_depth = Pixel(*before_frame->_images.at("Depth"), x, y).x;
                        changed_depth += std::abs(before_depth - Pixel(*committed_frame->_images.at("Depth"), x, y).x) > 1e-7f;
                        preview_differences += std::abs(before_depth - Pixel(*preview_frame->_images.at("Depth"), x, y).x) > 1e-7f;
                    }
                }
                Check(preview_differences == 0u && changed_depth > 10u, "M3 actual GPU depth is unchanged during preview and changes after publication");
                Check(TerrainContentHash(previous_asset->GetData()) == original_source_hash, "M3 retains immutable old render source across new frames");
                TerrainOperation paint;
                paint._id = Guid::Generate();
                paint._kind = ETerrainOperation::kPaintLayer;
                paint._layer = source._layers[1u]._guid;
                paint._region._kind = ETerrainRegion::kCircle;
                paint._region._center = {256.0f * spacing.x, 256.0f * spacing.y};
                paint._region._radius = 16.0f * std::min(spacing.x, spacing.y);
                TerrainData painted;
                Check(ApplyTerrainOperations(skipped, std::span(&paint, 1u), painted, edit, &error) && edit._changed_weight_texels > 0u,
                      "M4 PaintLayer creates weight-only change blocks");
                const auto paint_revision = publish(painted);
                const auto painted_frame = phase("m4-weight-only-publication", true);
                u32 painted_color_pixels = 0u;
                for (u32 y = 0u; y < kHeight; ++y)
                {
                    for (u32 x = 0u; x < kWidth; ++x)
                    {
                        const auto before_color = Pixel(*committed_frame->_images.at("GBuffer1"), x, y);
                        const auto after_color = Pixel(*painted_frame->_images.at("GBuffer1"), x, y);
                        painted_color_pixels += before_color != after_color;
                    }
                }
                for (const auto &status : pipeline.GetRenderer()->GetTerrainRuntimeStatuses())
                {
                    if (status._asset_guid == asset_ref.GetGuid())
                        Check(status._asset_revision == paint_revision && status._incremental_updates == 3u &&
                              status._height_region_uploads > 0u && status._weight_region_uploads > 0u && status._texture_generations == 1u,
                              "M4 PaintLayer copies only weight regions while preserving the texture generation");
                }
                Check(painted_color_pixels > 10u, "M4 GPU weight region changes rendered terrain albedo");
                const auto paint_blocks = edit._dirty_weight_blocks;
                edit._dirty_height_blocks.clear();
                edit._dirty_weight_blocks = paint_blocks;
                const auto undo_paint_revision = publish(skipped);
                const auto undo_paint_frame = phase("m4-weight-undo-publication", true);
                u32 undo_color_differences = 0u;
                for (u32 y = 0u; y < kHeight; ++y)
                {
                    for (u32 x = 0u; x < kWidth; ++x)
                    {
                        undo_color_differences += Pixel(*committed_frame->_images.at("GBuffer1"), x, y) !=
                            Pixel(*undo_paint_frame->_images.at("GBuffer1"), x, y);
                    }
                }
                Check(undo_color_differences == 0u, "M4 weight Undo restores the prior rendered terrain albedo");
                const auto redo_paint_revision = publish(painted);
                const auto redo_paint_frame = phase("m4-weight-redo-publication", true);
                u32 redo_color_differences = 0u;
                for (u32 y = 0u; y < kHeight; ++y)
                {
                    for (u32 x = 0u; x < kWidth; ++x)
                        redo_color_differences += Pixel(*undo_paint_frame->_images.at("GBuffer1"), x, y) !=
                            Pixel(*redo_paint_frame->_images.at("GBuffer1"), x, y);
                }
                Check(redo_color_differences > 10u, "M4 weight Redo reapplies rendered terrain albedo regions");
                for (const auto &status : pipeline.GetRenderer()->GetTerrainRuntimeStatuses())
                {
                    if (status._asset_guid == asset_ref.GetGuid())
                        Check(status._asset_revision == redo_paint_revision && status._incremental_updates == 5u &&
                              status._height_region_uploads > 0u && status._weight_region_uploads > 0u && status._texture_generations == 1u,
                              "M4 height/weight commit, Undo and Redo remain in one texture generation");
                }
                application.SetMultiThreadRendering(false);
                TerrainOperation sync_edit = operation;
                sync_edit._id = Guid::Generate();
                sync_edit._height = 1.0f;
                sync_edit._region._center = {640.0f * spacing.x, 640.0f * spacing.y};
                TerrainData sync_data;
                Check(ApplyTerrainOperations(painted, std::span(&sync_edit, 1u), sync_data, edit, &error) && edit.Changed(),
                      "M4 synchronous renderer mode receives a valid local height patch");
                const auto sync_revision = publish(sync_data);
                const auto sync_frame = phase("m4-synchronous-height-publication", true);
                for (const auto &status : pipeline.GetRenderer()->GetTerrainRuntimeStatuses())
                {
                    if (status._asset_guid == asset_ref.GetGuid())
                        Check(status._asset_revision == sync_revision && status._incremental_updates == 6u &&
                              status._height_region_uploads > 0u && status._weight_region_uploads > 0u && status._texture_generations == 1u,
                              "M4 synchronous mode keeps the validated generation and incremental regions");
                }
                auto *terrain_feature = dynamic_cast<TerrainRenderer *>(pipeline.GetRenderer()->FindFeature("Terrain"));
                Check(terrain_feature != nullptr, "M5 routes preview packets through the existing Terrain feature");
                const auto make_preview_update = [&](u64 generation, u64 from_sequence, u64 sequence,
                                                     const TerrainData &target, const TerrainEditResult &changes)
                {
                    TerrainRenderUpdate update;
                    update._asset_guid = asset_ref.GetGuid();
                    update._scene_identity = scene->ID();
                    update._base_revision = sync_revision;
                    update._session_generation = generation;
                    update._from_sequence = from_sequence;
                    update._sequence = sequence;
                    const auto copy = [&](const Vector<TerrainEditRect> &rects, u32 bytes_per_pixel, u32 resolution_x,
                                          const u8 *source_bytes, Vector<TerrainPreviewPatch> &patches)
                    {
                        for (const auto &rect : rects)
                        {
                            TerrainPreviewPatch patch;
                            patch._rect = rect;
                            const u32 width = rect._maximum.x - rect._minimum.x;
                            const u32 height = rect._maximum.y - rect._minimum.y;
                            patch._row_pitch = width * bytes_per_pixel;
                            patch._bytes.resize(static_cast<size_t>(patch._row_pitch) * height);
                            for (u32 row = 0u; row < height; ++row)
                            {
                                const size_t source_offset = (static_cast<size_t>(rect._minimum.y + row) * resolution_x + rect._minimum.x) * bytes_per_pixel;
                                memcpy(patch._bytes.data() + static_cast<size_t>(row) * patch._row_pitch,
                                       source_bytes + source_offset, patch._row_pitch);
                            }
                            patches.push_back(std::move(patch));
                        }
                    };
                    copy(changes._dirty_height_blocks, sizeof(f32), target._height_resolution.x,
                         reinterpret_cast<const u8 *>(target._heights.data()), update._height_patches);
                    copy(changes._dirty_weight_blocks, 4u, target._weight_resolution.x,
                         target._weights.data(), update._weight_patches);
                    return update;
                };
                TerrainOperation preview_operation = sync_edit;
                preview_operation._id = Guid::Generate();
                preview_operation._height = 3.0f;
                preview_operation._region._center = {512.0f * spacing.x, 512.0f * spacing.y};
                TerrainData preview_data;
                TerrainEditResult preview_result;
                Check(ApplyTerrainOperations(sync_data, std::span(&preview_operation, 1u), preview_data, preview_result, &error) &&
                      preview_result.Changed(), "M5 CPU private preview candidate builds without publishing");
                const auto preview_update = make_preview_update(10001u, 0u, 1u, preview_data, preview_result);
                application.SetMultiThreadRendering(true);
                Check(terrain_feature && terrain_feature->QueuePreviewUpdate(preview_update), "M5 async frame preview packet queues with owning blocks");
                TerrainRenderUpdate sequence_gap_preview = preview_update;
                sequence_gap_preview._from_sequence = 2u;
                sequence_gap_preview._sequence = 3u;
                Check(!terrain_feature->QueuePreviewUpdate(sequence_gap_preview), "Terrain mailbox rejects a preview sequence gap");
                Ref<TerrainCaptureFrame> m5_preview_frame;
                u32 preview_instances = 0u;
                for (u32 attempt = 0u; attempt < 4u && preview_instances < shared_instances; ++attempt)
                {
                    m5_preview_frame = phase("m5-async-preview-" + std::to_string(attempt), false);
                    preview_instances = 0u;
                    for (const auto &status : pipeline.GetRenderer()->GetTerrainRuntimeStatuses())
                    {
                        if (status._asset_guid == asset_ref.GetGuid() && status._preview_active &&
                            status._preview_generation == 10001u && status._preview_sequence == 1u)
                            ++preview_instances;
                    }
                }
                Check(preview_instances == shared_instances, "M5 async preview reaches every shared GUID instance in the editing scene");
                u32 preview_depth_pixels = 0u;
                for (u32 y = 0u; y < kHeight; ++y)
                {
                    for (u32 x = 0u; x < kWidth; ++x)
                        preview_depth_pixels += Pixel(*m5_preview_frame->_images.at("Depth"), x, y) != Pixel(*sync_frame->_images.at("Depth"), x, y);
                }
                Check(preview_depth_pixels > 10u, "M5 async preview changes actual GPU depth before publication");
                TerrainRenderUpdate cancel_preview = preview_update;
                cancel_preview._signal = ETerrainPreviewSignal::kCancel;
                cancel_preview._from_sequence = cancel_preview._sequence = 1u;
                Check(terrain_feature->TerminatePreview(cancel_preview), "M5 async cancel queues after the consumed preview sequence");
                const auto cancelled_frame = phase("m5-async-preview-cancel", false);
                u32 cancel_depth_differences = 0u;
                for (u32 y = 0u; y < kHeight; ++y)
                {
                    for (u32 x = 0u; x < kWidth; ++x)
                        cancel_depth_differences += Pixel(*cancelled_frame->_images.at("Depth"), x, y) != Pixel(*sync_frame->_images.at("Depth"), x, y);
                }
                Check(cancel_depth_differences == 0u, "M5 async cancel restores the unchanged published Terrain generation");
                Check(!terrain_feature->QueuePreviewUpdate(preview_update), "closed preview generation rejects a stale packet");

                application.SetMultiThreadRendering(false);
                const auto promote_update = make_preview_update(10002u, 0u, 1u, preview_data, preview_result);
                Check(terrain_feature->QueuePreviewUpdate(promote_update), "M5 synchronous frame preview packet queues");
                Ref<TerrainCaptureFrame> promote_preview_frame;
                bool promote_preview_ready = false;
                for (u32 attempt = 0u; attempt < 4u && !promote_preview_ready; ++attempt)
                {
                    promote_preview_frame = phase("m5-sync-preview-" + std::to_string(attempt), false);
                    for (const auto &status : pipeline.GetRenderer()->GetTerrainRuntimeStatuses())
                        promote_preview_ready = promote_preview_ready || (status._asset_guid == asset_ref.GetGuid() && status._preview_active &&
                            status._preview_generation == 10002u && status._preview_sequence == 1u);
                }
                Check(promote_preview_ready, "M5 synchronous mode consumes its private preview generation");
                edit = preview_result;
                const u64 promote_revision = publish(preview_data);
                TerrainRenderUpdate promote_terminal = promote_update;
                promote_terminal._signal = ETerrainPreviewSignal::kPromote;
                promote_terminal._from_sequence = promote_terminal._sequence = 1u;
                promote_terminal._published_revision = promote_revision;
                promote_terminal._target_content_hash = TerrainContentHash(preview_data);
                Check(terrain_feature->TerminatePreview(promote_terminal), "M5 publish queues matching preview promotion");
                const auto promoted_frame = phase("m5-preview-promoted", false);
                u32 promote_depth_differences = 0u;
                for (u32 y = 0u; y < kHeight; ++y)
                {
                    for (u32 x = 0u; x < kWidth; ++x)
                        promote_depth_differences += Pixel(*promoted_frame->_images.at("Depth"), x, y) !=
                            Pixel(*promote_preview_frame->_images.at("Depth"), x, y);
                }
                Check(promote_depth_differences == 0u, "M5 promote reuses the preview texture output without visible discontinuity");
                for (const auto &status : pipeline.GetRenderer()->GetTerrainRuntimeStatuses())
                {
                    if (status._asset_guid == asset_ref.GetGuid())
                        Check(status._asset_revision == promote_revision && !status._preview_active && status._preview_promotions == 1u &&
                              status._texture_generations == 1u && status._state == ETerrainDerivedState::kReady,
                              "M5 promote retains the exact GPU preview generation as the published generation");
                }
                const auto stale_revision_preview = make_preview_update(10003u, 0u, 1u, preview_data, preview_result);
                Check(terrain_feature->QueuePreviewUpdate(stale_revision_preview),
                      "Terrain mailbox accepts a well-formed candidate before owner revision validation");
                phase("m5-stale-base-revision-preview", false);
                bool stale_revision_active = false;
                for (const auto &status : pipeline.GetRenderer()->GetTerrainRuntimeStatuses())
                    stale_revision_active = stale_revision_active || (status._asset_guid == asset_ref.GetGuid() && status._preview_active &&
                        status._preview_generation == 10003u);
                Check(!stale_revision_active, "Terrain renderer rejects a preview based on a stale published revision");
                std::ofstream(s_output / "m3-derived.json") << "{\"revision\":" << sync_revision << ",\"shared_instances\":" << shared_instances
                    << ",\"paint_revision\":" << paint_revision << ",\"undo_paint_revision\":" << undo_paint_revision
                    << ",\"single_thread_revision\":" << sync_revision << ",\"promote_revision\":" << promote_revision
                    << ",\"painted_color_pixels\":" << painted_color_pixels << ",\"undo_color_differences\":" << undo_color_differences
                    << ",\"redo_color_differences\":" << redo_color_differences << ",\"preview_depth_pixels\":" << preview_depth_pixels
                    << ",\"cancel_depth_differences\":" << cancel_depth_differences << ",\"promote_depth_differences\":" << promote_depth_differences
                    << ",\"changed_depth_pixels\":" << changed_depth << ",\"preview_depth_differences\":" << preview_differences << "}\n";
            }
            else
            {
                auto *terrain_feature = dynamic_cast<TerrainRenderer *>(pipeline.GetRenderer()->FindFeature("Terrain"));
                Check(terrain_feature != nullptr, "production Terrain feature exposes fixed LOD diagnostic selection");
                const auto production_lod = phase("lod-production", false);
                terrain_feature->SetFixedLodDebug(0);
                const auto finest_lod = phase("lod-finest", false);
                SeamOracle(*production_lod, *finest_lod);
                main.Position({900, 2000, 512});
                main.SetLocalViewAxes({0, -1, 0}, {0, 0, 1});
                main.RecalculateMatrix(true);
                phase("motion-fixed-finest-reference", false);
                const auto immediate = [&](const String &label)
                {
                    auto frame = MakeRef<TerrainCaptureFrame>();
                    frame->_name = label;
                    for (u32 index = 0u; index < cameras.size(); ++index)
                        submit(index, index == 0u ? frame : nullptr);
                    finish_frame();
                    WaitAndSave(frame);
                    return frame;
                };
                auto *transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(first_entity);
                const auto old_translation = transform->GetLocalPosition();
                Check(transform->SetLocalPosition(old_translation + Vector3f(1, 0, 0)), "translation changes at the completed frame boundary");
                scene->MarkEdited();
                const auto translated = immediate("translation-motion");
                MotionOracle(*translated, *scene, first_entity, {1, 0, 0});
                Check(transform->SetLocalPosition(old_translation), "restore Terrain translation at completed frame boundary");
                scene->MarkEdited();
                settle();
                pipeline.GetRenderer()->SetShadingMode(EShadingMode::kLitWireframe);
                u64 moving_previous = 0u;
                for (u32 frame = 0u; frame < 3u; ++frame)
                {
                    main.Position(main.Position() + Vector3f(2, 0, 0));
                    main.RecalculateMatrix(true);
                    const auto moving = immediate("lit-wireframe-moving-" + std::to_string(frame));
                    MotionOracle(*moving, *scene, first_entity, {0, 0, 0});
                    if (frame != 0u)
                        Check(moving->_frame == moving_previous + 1u, "LitWireframe moving camera captures are consecutive engine frames");
                    moving_previous = moving->_frame;
                }
                terrain_feature->SetFixedLodDebug(-1);
                auto *near_component = scene->GetRegister().GetComponent<ECS::TerrainComponent>(first_entity);
                const f32 previous_lod_error = near_component->_lod_error;
                near_component->_lod_error = .1f;
                scene->MarkEdited();
                main.Position({480, 100, 580});
                main.SetLocalViewAxes({0, -1, 0}, {0, 0, 1});
                main.RecalculateMatrix(true);
                settle();
                TerrainLodData near_lod;
                String lod_error;
                Check(BuildTerrainLod(previous_asset->GetData(), near_lod, &lod_error), "near wireframe CPU LOD tree builds from actual source");
                u64 near_previous_frame = 0u;
                for (u32 frame = 0u; frame < 3u; ++frame)
                {
                    main.Position(main.Position() + Vector3f(1, 0, 0));
                    main.RecalculateMatrix(true);
                    const auto near_wire = immediate("lit-wireframe-near-production-" + std::to_string(frame));
                    if (frame != 0u)
                        Check(near_wire->_frame == near_previous_frame + 1u, "near production LitWireframe captures are consecutive engine frames");
                    near_previous_frame = near_wire->_frame;
                    const auto &camera = *near_wire->_camera;
                    const f32 projection_scale = std::max(std::abs(camera.GetProj()[1][1]), 1e-6f);
                    TerrainLodView selection_view;
                    selection_view._camera_position = camera.Position();
                    Check(ResolveTerrainTranslation(*scene, first_entity, selection_view._translation), "near CPU selector uses actual instance translation");
                    selection_view._perspective = std::abs(camera.GetProj()[3][3]) < .5f;
                    selection_view._fov_y_radians = 2.0f * std::atan(1.0f / projection_scale);
                    selection_view._orthographic_height = 2.0f / projection_scale;
                    selection_view._viewport_height = static_cast<f32>(kHeight);
                    selection_view._near_distance = std::max(camera.Near(), .001f);
                    selection_view._lod_error = near_component->_lod_error;
                    selection_view._frustum = camera.GetViewFrustum();
                    selection_view._cull = true;
                    selection_view._fixed_lod = -1;
                    selection_view._capacity = 262144u;
                    TerrainPatchSelection selection;
                    Check(SelectTerrainPatches(near_lod, selection_view, selection, &lod_error), "near CPU selector uses captured production camera parameters");
                    u32 seam_patches = 0u;
                    std::ofstream patches(s_output / (near_wire->_name + "-cpu-patches.csv"));
                    patches << "cell_x,cell_z,lod,edge_mask\n";
                    for (const auto &patch : selection._patches)
                    {
                        seam_patches += patch._edge_mask != 0u;
                        patches << patch._cell_origin.x << ',' << patch._cell_origin.y << ',' << patch._lod << ',' << patch._edge_mask << '\n';
                    }
                    std::ofstream metrics(s_output / (near_wire->_name + "-cpu-selection.json"));
                    metrics << "{\"source\":\"CPU selector using captured camera; not a GPU list readback\",\"selected\":" << selection._selected_patches
                            << ",\"visible\":" << selection._patches.size() << ",\"seam_patches\":" << seam_patches << ",\"lod_histogram\":[";
                    for (u32 lod = 0u; lod < selection._lod_histogram.size(); ++lod)
                        metrics << (lod ? "," : "") << selection._lod_histogram[lod];
                    metrics << "]}\n";
                }
                near_component->_lod_error = previous_lod_error;
                scene->MarkEdited();
                pipeline.GetRenderer()->SetShadingMode(EShadingMode::kLit);
                const auto mesh_entity = scene->GetRegister().GetEntity<ECS::StaticMeshComponent>(0u);
                const auto occluder = scene->GetRegister().GetComponent<ECS::TransformComponent>(mesh_entity)->GetLocalPosition();
                const auto near_position = occluder + Vector3f(0, 14, -35);
                const auto near_forward = Normalize(occluder - near_position);
                main.Position(near_position);
                main.SetLocalViewAxes(near_forward, {0, 1, 0});
                main.RecalculateMatrix(true);
                const auto near_capture = phase("near-shadow-occlusion", false, true);
                ShadowOracle(*near_capture, *scene);
                const auto occluder_pixel = near_capture->_camera->WorldToScreen(occluder);
                const u32 pixel_x = static_cast<u32>(std::clamp(occluder_pixel.x, 0.0f, static_cast<f32>(kWidth - 1u)));
                const u32 pixel_y = static_cast<u32>(std::clamp(occluder_pixel.y, 0.0f, static_cast<f32>(kHeight - 1u)));
                TerrainHit behind_mesh;
                const auto direction = near_capture->_camera->ScreenToWorld({pixel_x + .5f, pixel_y + .5f});
                Check(RaycastTerrain(previous_asset->GetData(), Ray(near_position, direction), 4000, behind_mesh), "ordinary mesh has canonical terrain behind it");
                const auto terrain_clip = TransformVector(near_capture->_camera->GetViewProjNoJitter(), Vector4f(behind_mesh._sample._position, 1));
                const f32 mesh_depth = Pixel(*near_capture->_images.at("Depth"), pixel_x, pixel_y).x;
                const f32 terrain_depth = terrain_clip.z / terrain_clip.w;
                Check((kZNear > kZFar ? mesh_depth - terrain_depth : terrain_depth - mesh_depth) > .00001f,
                      "real ordinary Mesh occludes terrain in the shared raster depth target");
                main.Position({512, 350, -380});
                main.SetLocalViewAxes({0, -.35f, 1}, {0, 1, 0});
                main.RecalculateMatrix(true);
                auto changed_data = previous_asset->GetData();
                for (auto &height : changed_data._heights)
                    height += 2.0f;
                auto changed = MakeRef<TerrainAsset>("Runtime publication test");
                String terrain_error;
                Check(changed->SetData(std::move(changed_data), &terrain_error) &&
                      AssetSystem::Get().Authoring().Create(record->_uri, changed, true)._success,
                      "runtime-only source publication uses normal asset ownership without saving the fixture");
                const auto published = phase("published", true);
                const auto refreshed = pipeline.GetRenderer()->GetTerrainRuntimeStatuses();
                Check(std::all_of(refreshed.begin(), refreshed.end(), [](const TerrainRenderStatus &status)
                      { return status._state == ETerrainDerivedState::kReady && status._asset_revision == status._ready_revision; }),
                      "shared instances become render-ready after source publication");
                Check(previous_asset->GetData()._heights[0u] + 2.0f == changed->GetData()._heights[0u],
                      "old exact source remains immutable across recorded frames");
                main.Position(near_position);
                main.SetLocalViewAxes(near_forward, {0, 1, 0});
                main.RecalculateMatrix(true);
                phase("before-disable-current-revision", false);
                scene->GetRegister().SetComponentEnabled<ECS::TerrainComponent>(first_entity, false);
                scene->MarkEdited();
                const auto disabled = phase("disabled", false, true);
                u32 removed_depth_pixels = 0u;
                for (u32 y = 0u; y < kHeight; y += 4u)
                {
                    for (u32 x = 0u; x < kWidth; x += 4u)
                    {
                        const f32 before_depth = Pixel(*near_capture->_images.at("Depth"), x, y).x;
                        const f32 after_depth = Pixel(*disabled->_images.at("Depth"), x, y).x;
                        if (std::abs(before_depth - kZFar) > 1e-6f && std::abs(after_depth - kZFar) < 1e-6f)
                            ++removed_depth_pixels;
                    }
                }
                Check(removed_depth_pixels > 100u, "disabling actual Terrain removes its raster depth over a measured image region");
                Check(std::abs(Pixel(*disabled->_images.at("Depth"), pixel_x, pixel_y).x - mesh_depth) < .00001f,
                      "foreground ordinary Mesh retains its depth after Terrain is disabled");
                Check(disabled->_images.contains("Shadow"), "disabled comparison retains an actual shadow capture");
                const auto &old_shadow = *near_capture->_images.at("Shadow");
                const auto &new_shadow = *disabled->_images.at("Shadow");
                u32 removed_shadow_pixels = 0u;
                for (u32 y = 0u; y < old_shadow._height; y += 16u)
                {
                    for (u32 x = 0u; x < old_shadow._width; x += 16u)
                    {
                        if (std::abs(Pixel(old_shadow, x, y).x - kZFar) > 1e-6f && std::abs(Pixel(new_shadow, x, y).x - kZFar) < 1e-6f)
                            ++removed_shadow_pixels;
                    }
                }
                Check(removed_shadow_pixels > 50u, "Terrain caster removal changes measured directional shadow depth while ordinary Mesh remains");
                auto *physics = scene->GetRegister().GetSystem<ECS::Physics3DSystem>();
                Check(physics && !physics->HasBody(first_entity), "disabled instance has no collision body");
                scene->GetRegister().SetComponentEnabled<ECS::TerrainComponent>(first_entity, true);
                scene->MarkEdited();
                const auto reenabled = immediate("reenabled-first-frame");
                Check(reenabled->_camera->GetTemporalHistoryResetRevision() > disabled->_camera->GetTemporalHistoryResetRevision(),
                      "same-pose re-enabled Terrain invalidates history from frames where its geometry was absent");
                Check(physics->HasBody(first_entity), "re-enabled instance reinstalls its collision body");
                scene->GetRegister().RemoveComponent<ECS::TerrainComponent>(first_entity);
                scene->MarkEdited();
                const auto removed = phase("removed", false);
                Check(!physics->HasBody(first_entity), "removed Terrain keeps no collision body");
                scene->GetRegister().AddComponent<ECS::TerrainComponent>(first_entity)._terrain = asset_ref;
                scene->MarkStructureChanged();
                const auto readded = immediate("readded-same-entity-first-frame");
                Check(readded->_camera->GetTemporalHistoryResetRevision() > removed->_camera->GetTemporalHistoryResetRevision(),
                      "removing and re-adding Terrain on the same full Entity invalidates its missing-frame history");
                Check(physics->HasBody(first_entity), "re-added Terrain reinstalls collision for the same full Entity");
                scene = SceneMgr::Get().OpenScene("project://Scenes/Variants.almap");
                Check(scene != nullptr, "actual SceneMgr switch to variants succeeds at the frame join");
                main.Position({200, 180, -170});
                main.SetLocalViewAxes({0, -.5f, 1}, {0, 1, 0});
                main.RecalculateMatrix(true);
                phase("scene-switch", true);
            }
            application.SetMultiThreadRendering(false);
            GraphicsContext::Get().WaitForGpu();
            RenderPipeline::Register(nullptr);
        }
        native.Stop();
        application.Finalize();
        initialized = false;
    }
    catch (const std::exception &error)
    {
        failure = error.what();
        std::cerr << "TerrainRenderSmoke FAIL: " << failure << '\n';
        native.Stop();
        if (initialized)
        {
            application.SetMultiThreadRendering(false);
            application.Finalize();
        }
    }
    if (failure.empty())
    {
        std::ifstream validation_file(s_output / "NativeValidation.json");
        const String validation((std::istreambuf_iterator<char>(validation_file)), std::istreambuf_iterator<char>());
        Check(validation.find("\"completed\":true") != String::npos && validation.find("\"errors\":0") != String::npos,
              "DX12 debug-layer validation completed with no errors/corruption");
    }
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    writer.StartObject();
    writer.Key("passed"); writer.Bool(failure.empty());
    writer.Key("failure"); writer.String(failure.c_str());
    writer.Key("checks"); writer.Uint(s_checks.load());
    writer.Key("native_errors"); writer.Uint(native._errors.load());
    writer.Key("native_warnings"); writer.Uint(native._warnings.load());
    writer.Key("scope"); writer.String("Production offscreen main/secondary/probe raster, raw GBuffer/depth/motion/final and independent CPU pixel oracles");
    writer.Key("editor_picking_player"); writer.String("separate_acceptance_required");
    writer.EndObject();
    std::ofstream(s_output / "result.json") << buffer.GetString();
    std::cout << "TerrainRenderSmoke " << (failure.empty() ? "PASS" : "FAIL") << " checks=" << s_checks.load() << '\n';
    LogMgr::Shutdown();
    return failure.empty() ? 0 : 1;
}
