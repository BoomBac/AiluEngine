#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Camera.h"
#include "Render/Foliage/FoliageRenderer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/ImageCapture/PngCaptureEncoder.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/FoliageComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"

#include <d3d12sdklayers.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <regex>
#include <source_location>
#include <stdexcept>
#include <thread>

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::SceneManagement;
namespace fs = std::filesystem;

namespace
{
    constexpr u32 kWidth = 320u;
    constexpr u32 kHeight = 180u;

    struct TestLogScope
    {
        TestLogScope() { LogMgr::Init(); }
        ~TestLogScope() { LogMgr::Shutdown(); }
    };

    void Require(bool condition, StringView message, const std::source_location &location = std::source_location::current())
    {
        if (!condition)
            throw std::runtime_error(std::format("line {}: {}", location.line(), message));
        std::cout << "PASS " << message << '\n';
    }

    void WriteText(const fs::path &path, StringView contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        Require(file && static_cast<bool>(file.write(contents.data(), static_cast<std::streamsize>(contents.size()))),
                "could not write fixture file");
    }

    template<typename T> T ReadScalar(const u8 *bytes)
    {
        T value{};
        std::memcpy(&value, bytes, sizeof(value));
        return value;
    }

    f32 HalfToFloat(u16 bits)
    {
        const f32 sign = (bits & 0x8000u) ? -1.0f : 1.0f;
        const u32 exponent = (bits >> 10u) & 31u;
        const u32 mantissa = bits & 1023u;
        if (exponent == 31u)
            return std::numeric_limits<f32>::quiet_NaN();
        return sign * (exponent == 0u ? std::ldexp(static_cast<f32>(mantissa), -24)
                                      : std::ldexp(1.0f + mantissa / 1024.0f, static_cast<i32>(exponent) - 15));
    }

    Vector4f SamplePixel(const ImageCaptureCpuImage &image, u32 x, u32 y)
    {
        const auto &sub = image._sub_resources.front();
        const auto *row = sub._data + static_cast<size_t>(y) * sub._row_pitch;
        switch (image._format)
        {
        case EALGFormat::kALGFormatR8G8B8A8_UNORM:
        case EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB:
            return Vector4f(row[x * 4u], row[x * 4u + 1u], row[x * 4u + 2u], row[x * 4u + 3u]) / 255.0f;
        case EALGFormat::kALGFormatR16G16B16A16_FLOAT:
            return Vector4f(HalfToFloat(ReadScalar<u16>(row + x * 8u)),
                            HalfToFloat(ReadScalar<u16>(row + x * 8u + 2u)),
                            HalfToFloat(ReadScalar<u16>(row + x * 8u + 4u)),
                            HalfToFloat(ReadScalar<u16>(row + x * 8u + 6u)));
        case EALGFormat::kALGFormatR32G32B32A32_FLOAT:
            return Vector4f(ReadScalar<f32>(row + x * 16u), ReadScalar<f32>(row + x * 16u + 4u),
                            ReadScalar<f32>(row + x * 16u + 8u), ReadScalar<f32>(row + x * 16u + 12u));
        case EALGFormat::kALGFormatR11G11B10_FLOAT:
        {
            const u32 bits = ReadScalar<u32>(row + x * 4u);
            const auto expand = [](u32 value, u32 mantissa_bits)
            {
                const u32 exponent = value >> mantissa_bits;
                const u32 mantissa = value & ((1u << mantissa_bits) - 1u);
                return exponent == 0u ? std::ldexp(static_cast<f32>(mantissa), -14 - static_cast<i32>(mantissa_bits))
                                      : std::ldexp(1.0f + static_cast<f32>(mantissa) / (1u << mantissa_bits),
                                                   static_cast<i32>(exponent) - 15);
            };
            return Vector4f(expand(bits & 2047u, 6u), expand((bits >> 11u) & 2047u, 6u), expand(bits >> 22u, 5u), 1.0f);
        }
        default:
            throw std::runtime_error("Unsupported capture format " + std::to_string(static_cast<u32>(image._format)));
        }
    }

    struct CaptureFrame
    {
        String _name;
        u64 _view_id = 0u;
        u64 _frame_id = 0u;
        std::mutex _mutex;
        std::map<String, Ref<const ImageCaptureCpuImage>> _images;
        Vector<ImageCaptureSessionId> _sessions;
        u32 _expected = 0u;
    };

    CaptureGraphCompletion MakeCaptureCompletion(const Ref<CaptureFrame> &frame, const fs::path &output)
    {
        return [frame, output](RDG::RenderGraph &graph, RDG::RGHandle output_handle, RenderPassContext &data)
        {
            frame->_view_id = data._view._view_id;
            frame->_frame_id = data._frame._frame_index;
            const std::array<std::pair<String, RDG::RGHandle>, 3> targets = {{
                {"GBuffer1", data._rg_handles._gbuffers[1]},
                {"Motion", data._rg_handles._motion_vector_tex},
                {"Final", output_handle}
            }};
            for (const auto &[name, handle] : targets)
            {
                if (!handle.IsValid())
                    continue;
                ImageCaptureSequenceDesc seq;
                seq._output_directory = output.wstring();
                seq._memory_sink = [frame, name](Ref<const ImageCaptureCpuImage> image, u64)
                {
                    std::lock_guard lock(frame->_mutex);
                    frame->_images[name] = std::move(image);
                };
                const auto session = ImageCaptureService::BeginSequence(seq);
                Require(session != 0u, "begin memory capture session " + name);
                frame->_sessions.push_back(session);
                ++frame->_expected;
                graph.AddPass("FoliageSmokeCapture/" + name, {}, [handle](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(handle, EResourceUsage::kCopySrc);
                }, [handle, session, name](RDG::RenderGraph &exec_graph, CommandBuffer *cmd, const RenderPassContext &)
                {
                    ImageCaptureTextureDesc src;
                    src._debug_name = name;
                    src._all_sub_resources = false;
                    src._array_slice = 0u;
                    src._has_explicit_restore_state = true;
                    src._restore_state = EResourceState::kCopySource;
                    Require(ImageCaptureService::TryCapture(session, *cmd, exec_graph.Resolve<Texture>(handle), src),
                            "record graph capture " + name);
                });
            }
        };
    }

    void WaitAndSaveCaptures(const Ref<CaptureFrame> &frame, const fs::path &output)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (;;)
        {
            ImageCaptureService::Tick();
            {
                std::lock_guard lock(frame->_mutex);
                if (frame->_images.size() >= frame->_expected)
                    break;
            }
            Require(std::chrono::steady_clock::now() < deadline, "capture timed out for " + frame->_name);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        for (const auto session : frame->_sessions)
            ImageCaptureService::ReleaseMemorySession(session);
        fs::create_directories(output / "captures");
        for (const auto &[name, image] : frame->_images)
        {
            Require(image != nullptr && image->_width == kWidth && image->_height == kHeight, "capture size matches " + name);
            if (name == "Final" || name == "GBuffer1")
            {
                for (u32 y = 0u; y < kHeight; ++y)
                {
                    for (u32 x = 0u; x < kWidth; ++x)
                    {
                        const Vector4f p = SamplePixel(*image, x, y);
                        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                            throw std::runtime_error("Non-finite pixel in " + name);
                    }
                }
                Require(true, "all pixels finite in " + name);
                String encode_err;
                PngCaptureEncoder encoder;
                encoder.Encode(*image, (output / "captures" / (frame->_name + "-" + name + ".png")).wstring(), encode_err);
            }
        }
    }

    Ref<Mesh> CreateGrassTuftMesh()
    {
        auto mesh = MakeRef<Mesh>("GrassTuft");
        // Crossed two-quad grass tuft (4 triangles, double-sided rendered via Cull: Off)
        const std::array<Vector3f, 8> positions{{
            {-0.22f, 0.0f, 0.0f}, {0.22f, 0.0f, 0.0f}, {0.18f, 0.85f, 0.0f}, {-0.18f, 0.85f, 0.0f},
            {0.0f, 0.0f, -0.22f}, {0.0f, 0.0f, 0.22f}, {0.0f, 0.85f, 0.18f}, {0.0f, 0.85f, -0.18f}
        }};
        const std::array<Vector3f, 8> normals{{
            {0, 0, -1}, {0, 0, -1}, {0, 0.2f, -1}, {0, 0.2f, -1},
            {1, 0, 0}, {1, 0, 0}, {1, 0.2f, 0}, {1, 0.2f, 0}
        }};
        const std::array<Vector4f, 8> tangents{{
            {1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1},
            {0, 0, 1, 1}, {0, 0, 1, 1}, {0, 0, 1, 1}, {0, 0, 1, 1}
        }};
        const std::array<Vector2f, 8> uvs{{
            {0, 0}, {1, 0}, {1, 1}, {0, 1},
            {0, 0}, {1, 0}, {1, 1}, {0, 1}
        }};
        const std::array<u32, 12> indices{
            0u, 1u, 2u, 0u, 2u, 3u,
            4u, 5u, 6u, 4u, 6u, 7u
        };
        const AABB box{{-0.25f, 0.0f, -0.25f}, {0.25f, 0.9f, 0.25f}};
        const std::array<AABB, 2> bounds{box, box};
        mesh->SetVertices(std::span<const Vector3f>(positions));
        mesh->SetNormals(std::span<const Vector3f>(normals));
        mesh->SetTangents(std::span<const Vector4f>(tangents));
        mesh->SetUVs(std::span<const Vector2f>(uvs));
        mesh->AddSubmesh(std::span<const u32>(indices));
        mesh->SetBounds(std::span<const AABB>(bounds));
        mesh->BuildDerivedData();
        mesh->Apply();
        return mesh;
    }

    struct SmokeApplication : public Application
    {
        using Application::LogicLoop;
        using Application::WaitForRender;
    };

    struct CaptureStats
    {
        u32 _nonblack_final_pixels = 0u;
        f64 _total_final_green = 0.0;
        u32 _green_gbuffer_pixels = 0u;
        u32 _nonzero_motion_pixels = 0u;
    };

    CaptureStats AnalyzeFrame(const CaptureFrame &frame)
    {
        CaptureStats stats{};
        const auto &final_img = *frame._images.at("Final");
        const auto &gbuf1_img = *frame._images.at("GBuffer1");
        const auto &motion_img = *frame._images.at("Motion");
        f32 max_mv = 0.0f;
        f32 max_mz = 0.0f;
        f32 max_mw = 0.0f;
        u32 mw_pos = 0u;
        for (u32 y = 0u; y < kHeight; ++y)
        {
            for (u32 x = 0u; x < kWidth; ++x)
            {
                const Vector4f fp = SamplePixel(final_img, x, y);
                if (fp.x + fp.y + fp.z > 0.02f)
                    ++stats._nonblack_final_pixels;
                stats._total_final_green += std::max(0.0f, fp.y);

                const Vector4f gp = SamplePixel(gbuf1_img, x, y);
                if (gp.y > gp.x * 1.15f && gp.y > 0.1f)
                    ++stats._green_gbuffer_pixels;

                const Vector4f mv = SamplePixel(motion_img, x, y);
                if (!std::isfinite(mv.x) || !std::isfinite(mv.y))
                    throw std::runtime_error("Non-finite motion vector pixel");
                const f32 mag = std::max(std::abs(mv.x), std::abs(mv.y));
                max_mv = std::max(max_mv, mag);
                max_mz = std::max(max_mz, std::abs(mv.z));
                max_mw = std::max(max_mw, mv.w);
                if (mv.w > 0.5f)
                    ++mw_pos;
                if (mag > 1e-4f)
                    ++stats._nonzero_motion_pixels;
            }
        }
        std::cout << std::format("INFO max_mv={:.6f} max_mz={:.6f} max_mw={:.3f} mw_pos={}\n", max_mv, max_mz, max_mw, mw_pos);
        return stats;
    }
}

int wmain(int argc, wchar_t **argv)
{
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    TestLogScope log_scope;
    SmokeApplication app;
    bool app_initialized = false;
    bool native_report_enabled = false;
    try
    {
        Require(argc == 3, "usage: FoliageRenderSmoke <fresh-output-dir> <engine-res-root>");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(!fs::exists(output) || fs::is_empty(output), "FoliageRenderSmoke requires a fresh output directory");

        fs::create_directories(output / "Engine");
        fs::create_directories(output / "project" / "Assets" / "Scenes");
        fs::create_directories(output / "project" / "Library" / "ShaderDDC");
        fs::create_directories(output / "Cache" / "ShaderDDC");
        WriteText(output / "project" / "Library" / "AssetDatabase.json", R"({"assets":[]})");
        WriteText(output / "project" / "Smoke.ailuproject",
                  R"({"_file_version":1,"_project_name":"Foliage Smoke","_project_guid":"c891f2a0-52b4-4f10-8a11-77e004318801",)"
                  R"("_startup_scene":"Assets/Scenes/FoliageSmoke.almap"})");
        WriteText(output / "Engine" / "assetdb.alasset", R"({"assets":[]})");
        WriteText(output / "EngineConfig.json",
                  R"({"None":0,"Default":1,"ShadowCaster":65536,"All":4294967295,"MaxRenderObjectPerTask":512,"isMultiThreadRender":false,)"
                  R"("enable_graphics_job":false,"_enable_d3d12_debug_layer":true,"_enable_rdc":false,"_enable_pix":false})");
        fs::current_path(output);
        Application::SetAppCachePath((output / "Cache").wstring());
        Application::SetEngineConfigPath((output / "EngineConfig.json").wstring());
        const fs::path native_report = output / "D3D12Validation.json";
        Require(_putenv_s("AILU_D3D12_VALIDATION_REPORT", native_report.string().c_str()) == 0, "configure D3D12 validation report");
        native_report_enabled = true;

        Microsoft::WRL::ComPtr<ID3D12Debug1> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
            debug->EnableDebugLayer();

        ApplicationDesc app_desc;
        app_desc._window_width = app_desc._gameview_width = kWidth;
        app_desc._window_height = app_desc._gameview_height = kHeight;
        ApplicationInitContext init;
        init._project_file_path = (output / "project" / "Smoke.ailuproject").wstring();
        init._runtime_engine_root = engine_res.wstring();
        init._graphics_mode = EApplicationGraphicsMode::kOffscreen;
        init._batch = true;
        init._enable_audio = false;
        init._fixed_delta_seconds = 1.0f / 30.0f;
        Require(app.Initialize(app_desc, init) == 0, "offscreen Application initializes");
        app_initialized = true;
        app.SetMultiThreadRendering(false);

        FoliageViewStats view_stats{};
        Renderer::FrameScenePreparationStats prep_stats{};
        CaptureStats stats_on{};
        CaptureStats stats_off{};
        {
            auto foliage_shader = AssetSystem::Get().LoadSnapshot<Shader>("engine://Shaders/hlsl/foliage_lit.alasset");
        Require(foliage_shader != nullptr, "foliage_lit shader loads");

        auto grass_mesh = CreateGrassTuftMesh();
        const auto saved_mesh = AssetSystem::Get().Authoring().CreateAndSave("project://Foliage/GrassTuft.alasset", grass_mesh);
        Require(saved_mesh._success && !saved_mesh._guid.IsEmpty(), "save GrassTuft mesh asset");

        auto grass_mat = MakeRef<Material>(foliage_shader.get(), "MAT_FoliageSmoke");
        grass_mat->SetVector("_AlbedoValue", Vector4f(0.22f, 0.58f, 0.16f, 1.0f));
        grass_mat->SetVector("_SubsurfaceColor", Vector4f(0.45f, 0.85f, 0.22f, 1.0f));
        grass_mat->SetFloat("_SubsurfaceIntensity", 0.75f);
        grass_mat->SetFloat("_RoughnessValue", 0.6f);
        grass_mat->SetFloat("_WindStrength", 0.11f);
        grass_mat->SetFloat("_WindFlutter", 0.025f);
        grass_mat->SetFloat("_WindSpatialFrequency", 1.1f);
        const auto saved_mat = AssetSystem::Get().Authoring().CreateAndSave("project://Foliage/MAT_FoliageSmoke.alasset", grass_mat);
        Require(saved_mat._success && !saved_mat._guid.IsEmpty(), "save MAT_FoliageSmoke material asset");

        auto alpha_mat = MakeRef<Material>(foliage_shader.get(), "MAT_FoliageAlphaSmoke");
        alpha_mat->EnableKeyword("ALPHA_TEST");
        alpha_mat->SetTexture("_AlbedoTex", Texture::s_p_default_white);
        Require(!alpha_mat->IsStandardLit() && alpha_mat->IsTextureUsed(ETextureUsage::kAlbedo) &&
                    alpha_mat->ActiveKeywords(0u).contains("ALPHA_TEST"),
                "foliage_lit preserves ALPHA_TEST keyword and tracks standard texture bindings without IsStandardLit");
        Require(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "save project AssetDatabase");

        // Build Scene with: (1) FoliageComponent (near + far chunks), (2) manual StaticMeshComponent sharing same Material, (3) backlit DirectionalLight.
        auto scene = MakeRef<Scene>("FoliageSmoke");
        const ECS::Entity light_entity = scene->AddObject("BacklightSun");
        auto *light_tx = scene->GetRegister().GetComponent<ECS::TransformComponent>(light_entity);
        light_tx->SetLocalRotation(Quaternion::EulerAngles(15.0f, 0.0f, 0.0f));
        auto &light = scene->GetRegister().AddComponent<ECS::LightComponent>(light_entity);
        light._type = ECS::ELightType::kDirectional;
        light._light._light_color = Color(1.0f, 0.96f, 0.90f, 1.0f);
        light._light._intensity = 3.5f;
        light._shadow._is_cast_shadow = true;

        const ECS::Entity wind_entity = scene->AddObject("GlobalWind");
        auto &global_wind = scene->GetRegister().AddComponent<ECS::WindGlobalComponent>(wind_entity);
        global_wind._direction = Vector3f(1.0f, 0.0f, 0.35f);
        global_wind._speed = 2.0f;
        global_wind._gust_strength = 0.5f;
        global_wind._gust_frequency = 0.6f;
        global_wind._gust_spatial_frequency = 0.15f;
        global_wind._turbulence = 0.25f;

        // Manual StaticMeshComponent using the exact same Shader & Material
        const ECS::Entity manual_entity = scene->AddObject("ManualGrassTuft");
        auto *manual_tx = scene->GetRegister().GetComponent<ECS::TransformComponent>(manual_entity);
        manual_tx->SetLocalPosition(Vector3f(-3.0f, 0.0f, 6.0f));
        auto &manual_mesh = scene->GetRegister().AddComponent<ECS::StaticMeshComponent>(manual_entity);
        manual_mesh._p_mesh = AssetSystem::Get().GetHandle<Mesh>(saved_mesh._guid).ResolveMutableSnapshot();
        manual_mesh._p_mats.push_back(AssetSystem::Get().GetHandle<Material>(saved_mat._guid).ResolveMutableSnapshot());
        manual_mesh._motion_vector_type = ECS::EMotionVectorType::kPerObject;

        // FoliageComponent: 2500 near blades (z in [4, 24]) + 400 far blades (z in [120, 130]) beyond cull_distance=50
        const ECS::Entity foliage_entity = scene->AddObject("GrassField");
        auto &foliage = scene->GetRegister().AddComponent<ECS::FoliageComponent>(foliage_entity);
        ECS::FoliageLayerDesc layer{};
        layer._mesh = AssetSystem::Get().Load<Mesh>(saved_mesh._guid);
        layer._material = AssetSystem::Get().Load<Material>(saved_mat._guid);
        layer._cull_distance = 50.0f;
        layer._fade_range = 10.0f;
        layer._shadow_cull_distance = 35.0f;
        layer._cast_shadow = true;
        foliage._layers.push_back(std::move(layer));

        Vector<ECS::FoliagePlacementInput> placements;
        placements.reserve(2900u);
        for (u32 iz = 0u; iz < 50u; ++iz)
        {
            for (u32 ix = 0u; ix < 50u; ++ix)
            {
                ECS::FoliagePlacementInput p{};
                p._layer_index = 0u;
                p._position = Vector3f(-10.0f + ix * 0.4f, 0.0f, 4.0f + iz * 0.4f);
                p._scale = Vector3f(1.0f, 1.0f, 1.0f);
                p._yaw_rad = static_cast<f32>((ix * 13u + iz * 7u) % 628u) * 0.01f;
                p._seed = static_cast<f32>((ix + iz * 3u) % 100u) * 0.01f;
                placements.push_back(p);
            }
        }
        for (u32 iz = 0u; iz < 20u; ++iz)
        {
            for (u32 ix = 0u; ix < 20u; ++ix)
            {
                ECS::FoliagePlacementInput p{};
                p._layer_index = 0u;
                p._position = Vector3f(-10.0f + ix * 0.5f, 0.0f, 120.0f + iz * 0.5f);
                placements.push_back(p);
            }
        }
        String build_err;
        Require(ECS::BuildFoliageChunks(foliage, placements, 32.0f, &build_err), "BuildFoliageChunks succeeds");
        const u32 built_chunk_count = static_cast<u32>(foliage._chunks.size());
        Require(built_chunk_count >= 2u && foliage._instances.size() == 2900u, "built near and far foliage chunks");

        // Save and reopen Scene to verify EntitySerializer round-trip
        auto scene_doc = MakeRef<SceneAssetDocument>();
        Require(EntitySerializer::BuildSceneDocument(*scene, *scene_doc), "build SceneAssetDocument with FoliageComponent");
        const auto saved_scene = AssetSystem::Get().Authoring().CreateAndSave("project://Scenes/FoliageSmoke.almap", scene_doc);
        Require(saved_scene._success && !saved_scene._guid.IsEmpty(), "save FoliageSmoke scene");
        Require(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "persist asset db after scene save");

        auto reopened = SceneMgr::Get().OpenScene("project://Scenes/FoliageSmoke.almap");
        Require(reopened != nullptr, "reopen FoliageSmoke scene");
        const auto &reopened_foliage_view = reopened->GetRegister().View<ECS::FoliageComponent>();
        Require(reopened_foliage_view.size() == 1u &&
                    reopened_foliage_view[0]._chunks.size() == built_chunk_count &&
                    reopened_foliage_view[0]._instances.size() == 2900u &&
                    reopened_foliage_view[0]._layers.size() == 1u,
                "FoliageComponent round-trips through EntitySerializer");
        auto &reopened_wind_view = reopened->GetRegister().View<ECS::WindGlobalComponent>();
        Require(reopened_wind_view.size() == 1u && reopened_wind_view[0]._speed == 2.0f,
                "WindGlobalComponent round-trips through EntitySerializer");

        RenderPipeline pipeline;
        RenderPipeline::Register(&pipeline);
        auto *renderer = pipeline.GetRenderer();
        Require(renderer != nullptr && renderer->FindFeature("Foliage") != nullptr, "FoliageRenderer registered as RenderFeature");
        renderer->SetFrameScenePreparationStatsEnabled(true);

        Camera cam(16.0f / 9.0f, 0.1f, 300.0f);
        auto target = RenderTexture::Create(kWidth, kHeight, "FoliageSmokeTarget", ERenderTargetFormat::kDefaultHDR);
        cam.OutputSize(kWidth, kHeight);
        cam.TargetTexture(target.get());
        cam.SetLens(55.0f, 16.0f / 9.0f, 0.1f, 300.0f);
        cam.Position({0.0f, 1.4f, -1.5f});
        cam.SetLocalViewAxes({0.0f, -0.15f, 1.0f}, {0.0f, 1.0f, 0.0f});
        cam.RecalculateMatrix(true);
        cam._anti_aliasing = EAntiAliasing::kTAA;

        // Warm up async PSOs/uploads, then capture consecutive wind-animated frames via Application::LogicLoop.
        const auto run_frame = [&](const Ref<CaptureFrame> &cap)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            TimeMgr::Get().Tick(0.025f);
            cam.PrepareRenderFrame(GraphicsContext::Get().GetFrameCount(), renderer->GetTextureMipBias());
            Require(pipeline.SubmitCapture(*reopened, cam, MakeCameraRenderRequest(),
                                           cap ? MakeCaptureCompletion(cap, output) : CaptureGraphCompletion{}) != 0u,
                    "queue foliage render frame");
            app.LogicLoop();
            app.WaitForRender();
            pipeline.SetRenderThreadFramePending(false);
            if (cap)
                WaitAndSaveCaptures(cap, output);
        };

        for (u32 warmup = 0u; warmup < 8u; ++warmup)
            run_frame(nullptr);

        auto frame_subsurface = MakeRef<CaptureFrame>();
        frame_subsurface->_name = "subsurface-on";
        run_frame(frame_subsurface);

        const auto *foliage_renderer = renderer->GetFoliageRenderer();
        const FoliageViewStats view_stats_local = foliage_renderer->GetViewStats(frame_subsurface->_view_id);
        view_stats = view_stats_local;
        Require(view_stats._total_chunks == built_chunk_count &&
                    view_stats._visible_chunks < view_stats._total_chunks &&
                    view_stats._visible_instances == 2500u,
                "far foliage chunk beyond cull_distance is culled while near chunks draw");

        prep_stats = renderer->GetFrameScenePreparationStats(*reopened, frame_subsurface->_frame_id);
        Require(prep_stats._available && prep_stats._primitive_count <= 4u,
                "ScenePrimitive count stays decoupled from 2900 foliage instances");

        stats_on = AnalyzeFrame(*frame_subsurface);
        std::cout << std::format("INFO stats_on: nonblack={} green_gbuf={} nonzero_mv={} total_green={:.3f}\n",
                                 stats_on._nonblack_final_pixels, stats_on._green_gbuffer_pixels,
                                 stats_on._nonzero_motion_pixels, stats_on._total_final_green);
        Require(stats_on._green_gbuffer_pixels > 500u && stats_on._nonblack_final_pixels > 500u,
                "foliage renders visible green GBuffer and lit Final pixels");
        Require(stats_on._nonzero_motion_pixels > 100u,
                "wind-animated foliage emits non-zero finite motion vectors");

        // Compare with SubsurfaceIntensity = 0.0 on both collinear backlight and off-axis cross-light.
        auto shared_mat = AssetSystem::Get().GetHandle<Material>(saved_mat._guid).ResolveMutableSnapshot();
        shared_mat->SetFloat("_SubsurfaceIntensity", 0.0f);
        auto frame_no_sss = MakeRef<CaptureFrame>();
        frame_no_sss->_name = "subsurface-off";
        run_frame(frame_no_sss);

        stats_off = AnalyzeFrame(*frame_no_sss);
        Require(stats_on._total_final_green > stats_off._total_final_green * 1.02,
                "backlit foliage subsurface transmission increases green radiance");

        // Off-axis light (85 deg yaw): verify diffuse backface + ambient transmission stay bright when view_dir and -light_dir diverge.
        for (ECS::Entity entity : reopened->GetRegister().EntityView<ECS::LightComponent>())
        {
            if (auto *tx = reopened->GetRegister().GetComponent<ECS::TransformComponent>(entity))
                tx->SetLocalRotation(Quaternion::EulerAngles(35.0f, 85.0f, 0.0f));
        }
        shared_mat->SetFloat("_SubsurfaceIntensity", 0.75f);
        auto frame_offaxis_on = MakeRef<CaptureFrame>();
        frame_offaxis_on->_name = "offaxis-subsurface-on";
        run_frame(frame_offaxis_on);
        const CaptureStats stats_offaxis_on = AnalyzeFrame(*frame_offaxis_on);

        shared_mat->SetFloat("_SubsurfaceIntensity", 0.0f);
        auto frame_offaxis_off = MakeRef<CaptureFrame>();
        frame_offaxis_off->_name = "offaxis-subsurface-off";
        run_frame(frame_offaxis_off);
        const CaptureStats stats_offaxis_off = AnalyzeFrame(*frame_offaxis_off);
        std::cout << std::format("INFO offaxis_on_green={:.3f} offaxis_off_green={:.3f}\n",
                                 stats_offaxis_on._total_final_green, stats_offaxis_off._total_final_green);
        Require(stats_offaxis_on._total_final_green > stats_offaxis_off._total_final_green * 1.05,
                "off-axis foliage subsurface transmission increases green radiance");

        // M1 extra validation: FoliageComponent::_wind_strength = 0 must switch off instanced wind animation.
        auto &foliage_components = reopened->GetRegister().View<ECS::FoliageComponent>();
        Require(!foliage_components.empty(), "reopened scene exposes FoliageComponent for wind override test");
        foliage_components[0]._wind_strength = 0.0f;
        shared_mat->SetFloat("_SubsurfaceIntensity", 0.75f);
        auto frame_wind_off = MakeRef<CaptureFrame>();
        frame_wind_off->_name = "wind-override-off";
        run_frame(frame_wind_off);
        const CaptureStats stats_wind_off = AnalyzeFrame(*frame_wind_off);
        std::cout << std::format("INFO wind_on_mv={} wind_off_mv={}\n",
                                 stats_offaxis_on._nonzero_motion_pixels, stats_wind_off._nonzero_motion_pixels);
        Require(stats_wind_off._nonzero_motion_pixels * 4u < stats_offaxis_on._nonzero_motion_pixels,
                "FoliageComponent::_wind_strength = 0.0f strongly reduces wind-animated motion pixels");

        reopened_wind_view[0]._enabled = false;
        auto frame_global_wind_off = MakeRef<CaptureFrame>();
        frame_global_wind_off->_name = "global-wind-off";
        run_frame(frame_global_wind_off);
        const CaptureStats stats_global_wind_off = AnalyzeFrame(*frame_global_wind_off);
        std::cout << std::format("INFO global_wind_off_mv={}\n", stats_global_wind_off._nonzero_motion_pixels);
        Require(stats_global_wind_off._nonzero_motion_pixels * 8u < stats_offaxis_on._nonzero_motion_pixels,
                "disabling WindGlobalComponent removes wind-animated motion vectors");
        reopened_wind_view[0]._enabled = true;

        // M1 extra validation: far fade keeps full-size dithered geometry instead of collapsing to zero volume.
        foliage_components[0]._visible = false;
        for (const ECS::Entity entity : reopened->GetRegister().EntityView<ECS::StaticMeshComponent>())
            reopened->GetRegister().SetComponentEnabled<ECS::StaticMeshComponent>(entity, false);
        const ECS::Entity fade_entity = reopened->AddObject("FadeField");
        auto &fade_foliage = reopened->GetRegister().AddComponent<ECS::FoliageComponent>(fade_entity);
        ECS::FoliageLayerDesc fade_layer{};
        fade_layer._mesh = AssetSystem::Get().Load<Mesh>(saved_mesh._guid);
        fade_layer._material = AssetSystem::Get().Load<Material>(saved_mat._guid);
        fade_layer._cull_distance = 112.0f;
        fade_layer._fade_range = 40.0f;
        fade_layer._shadow_cull_distance = 0.0f;
        fade_layer._cast_shadow = false;
        fade_foliage._layers.push_back(std::move(fade_layer));
        Vector<ECS::FoliagePlacementInput> fade_placements;
        fade_placements.reserve(192u);
        for (u32 iz = 0u; iz < 6u; ++iz)
        {
            for (u32 ix = 0u; ix < 32u; ++ix)
            {
                ECS::FoliagePlacementInput p{};
                p._layer_index = 0u;
                p._position = Vector3f(-31.0f + ix * 2.0f, 0.0f, 100.0f + iz * 0.6f);
                p._scale = Vector3f(8.0f, 8.0f, 8.0f);
                p._yaw_rad = static_cast<f32>((ix * 17u + iz * 5u) % 628u) * 0.01f;
                p._seed = static_cast<f32>((ix + iz * 7u) % 100u) * 0.01f;
                fade_placements.push_back(p);
            }
        }
        String fade_build_err;
        Require(ECS::BuildFoliageChunks(fade_foliage, fade_placements, 32.0f, &fade_build_err),
                "BuildFoliageChunks builds far fade field");
        auto frame_fade = MakeRef<CaptureFrame>();
        frame_fade->_name = "fade-field";
        run_frame(frame_fade);
        const CaptureStats stats_fade = AnalyzeFrame(*frame_fade);
        std::cout << std::format("INFO fade_green_gbuf={} fade_green_mv={}\n",
                                 stats_fade._green_gbuffer_pixels, stats_fade._nonzero_motion_pixels);
        Require(stats_fade._green_gbuffer_pixels > 80u,
                "far fade region keeps visible full-size dithered foliage instead of zero-volume collapse");

        RenderPipeline::Register(nullptr);
        }
        GraphicsContext::Get().WaitForGpu();
        app.Finalize();
        app_initialized = false;
        _putenv_s("AILU_D3D12_VALIDATION_REPORT", "");
        native_report_enabled = false;

        std::ifstream val_file(native_report, std::ios::binary);
        const String val_json((std::istreambuf_iterator<char>(val_file)), std::istreambuf_iterator<char>());
        Require(val_json.find(R"json("completed":true)json") != String::npos &&
                    val_json.find(R"json("errors":0)json") != String::npos,
                "D3D12 validation report completed with zero errors");

        WriteText(output / "FoliageRenderSmoke-report.json",
                  std::format("{{\"status\":\"PASS\",\"total_chunks\":{},\"visible_chunks\":{},\"visible_instances\":{},"
                              "\"scene_primitives\":{},\"green_gbuffer_pixels\":{},\"nonzero_mv_pixels\":{},"
                              "\"sss_on_green\":{:.3f},\"sss_off_green\":{:.3f}}}\n",
                              view_stats._total_chunks, view_stats._visible_chunks, view_stats._visible_instances,
                              prep_stats._primitive_count, stats_on._green_gbuffer_pixels, stats_on._nonzero_motion_pixels,
                              stats_on._total_final_green, stats_off._total_final_green));
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << "FoliageRenderSmoke FAILED: " << e.what() << '\n';
        if (app_initialized)
        {
            RenderPipeline::Register(nullptr);
            GraphicsContext::Get().WaitForGpu();
            app.Finalize();
        }
        if (native_report_enabled)
            _putenv_s("AILU_D3D12_VALIDATION_REPORT", "");
        return 1;
    }
}
