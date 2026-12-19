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

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <memory>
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
    constexpr u32 kFieldColumns = 200u;
    constexpr u32 kFieldRows = 500u;
    constexpr u32 kFieldInstances = kFieldColumns * kFieldRows;

    struct TestLogScope
    {
        TestLogScope() { LogMgr::Init(); }
        ~TestLogScope() { LogMgr::Shutdown(); }
    };

    void Require(bool condition, const String &message, const std::source_location &location = std::source_location::current())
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

    Ref<Mesh> CreateGrassTupleMesh()
    {
        auto mesh = MakeRef<Mesh>("GpuGrassTuft");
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
        const std::array<u32, 12> indices{0u, 1u, 2u, 0u, 2u, 3u, 4u, 5u, 6u, 4u, 6u, 7u};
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

    Ref<Mesh> CreateWallMesh()
    {
        auto mesh = MakeRef<Mesh>("GpuOccluderWall");
        const std::array<Vector3f, 4> positions{{
            {-80.0f, -40.0f, 0.0f}, {80.0f, -40.0f, 0.0f}, {80.0f, 40.0f, 0.0f}, {-80.0f, 40.0f, 0.0f}
        }};
        const std::array<Vector3f, 4> normals{{
            {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, -1.0f}
        }};
        const std::array<Vector4f, 4> tangents{{
            {1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}
        }};
        const std::array<Vector2f, 4> uvs{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
        const std::array<u32, 6> indices{0u, 1u, 2u, 0u, 2u, 3u};
        const AABB box{{-80.0f, -40.0f, -0.05f}, {80.0f, 40.0f, 0.05f}};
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

    u32 SumBucketInstances(const Vector<FoliageGpuBucketReadback> &buckets)
    {
        u32 total = 0u;
        for (const auto &bucket : buckets)
            total += bucket._instance_count;
        return total;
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
        Require(argc == 3, "usage: FoliageGpuDrivenSmoke <fresh-output-dir> <engine-res-root>");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(!fs::exists(output) || fs::is_empty(output), "FoliageGpuDrivenSmoke requires a fresh output directory");
        fs::create_directories(output / "Engine");
        fs::create_directories(output / "project" / "Assets" / "Scenes");
        fs::create_directories(output / "project" / "Library" / "ShaderDDC");
        fs::create_directories(output / "Cache" / "ShaderDDC");
        WriteText(output / "project" / "Library" / "AssetDatabase.json", R"({"assets":[]})");
        WriteText(output / "project" / "Smoke.ailuproject",
                  R"({"_file_version":1,"_project_name":"Foliage GPU Driven Smoke","_project_guid":"d7b3e6a2-1e8c-4c56-9a77-3f42d8174a10",)"
                  R"("_startup_scene":"Assets/Scenes/FoliageGpuDriven.almap"})");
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

        auto foliage_shader = AssetSystem::Get().LoadSnapshot<Shader>("engine://Shaders/hlsl/foliage_lit.alasset");
        Require(foliage_shader != nullptr, "foliage_lit shader loads");
        const auto grass_mesh = CreateGrassTupleMesh();
        const auto saved_mesh = AssetSystem::Get().Authoring().CreateAndSave("project://Foliage/GpuGrassTuft.alasset", grass_mesh);
        Require(saved_mesh._success && !saved_mesh._guid.IsEmpty(), "save GPU grass mesh asset");
        const auto wall_mesh = CreateWallMesh();
        const auto saved_wall = AssetSystem::Get().Authoring().CreateAndSave("project://Foliage/GpuOccluderWall.alasset", wall_mesh);
        Require(saved_wall._success && !saved_wall._guid.IsEmpty(), "save GPU occluder wall mesh asset");

        auto grass_mat = MakeRef<Material>(foliage_shader.get(), "MAT_GpuDrivenFoliage");
        grass_mat->SetVector("_AlbedoValue", Vector4f(0.22f, 0.58f, 0.16f, 1.0f));
        grass_mat->SetVector("_SubsurfaceColor", Vector4f(0.45f, 0.85f, 0.22f, 1.0f));
        grass_mat->SetFloat("_SubsurfaceIntensity", 0.0f);
        grass_mat->SetFloat("_RoughnessValue", 0.6f);
        const auto saved_mat = AssetSystem::Get().Authoring().CreateAndSave("project://Foliage/MAT_GpuDrivenFoliage.alasset", grass_mat);
        Require(saved_mat._success && !saved_mat._guid.IsEmpty(), "save GPU foliage material asset");
        Require(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "save project AssetDatabase");

        auto scene = MakeRef<Scene>("FoliageGpuDriven");
        const ECS::Entity light_entity = scene->AddObject("Sun");
        auto *light_tx = scene->GetRegister().GetComponent<ECS::TransformComponent>(light_entity);
        light_tx->SetLocalRotation(Quaternion::EulerAngles(25.0f, 0.0f, 0.0f));
        auto &light = scene->GetRegister().AddComponent<ECS::LightComponent>(light_entity);
        light._type = ECS::ELightType::kDirectional;
        light._light._light_color = Color(1.0f, 0.96f, 0.90f, 1.0f);
        light._light._intensity = 3.0f;

        const ECS::Entity wall_entity = scene->AddObject("OccluderWall");
        auto *wall_tx = scene->GetRegister().GetComponent<ECS::TransformComponent>(wall_entity);
        wall_tx->SetLocalPosition(Vector3f(0.0f, 0.0f, 12.0f));
        auto &wall = scene->GetRegister().AddComponent<ECS::StaticMeshComponent>(wall_entity);
        wall._p_mesh = AssetSystem::Get().GetHandle<Mesh>(saved_wall._guid).ResolveMutableSnapshot();
        wall._p_mats.push_back(AssetSystem::Get().GetHandle<Material>(saved_mat._guid).ResolveMutableSnapshot());

        const ECS::Entity foliage_entity = scene->AddObject("GpuDrivenField");
        auto &foliage = scene->GetRegister().AddComponent<ECS::FoliageComponent>(foliage_entity);
        foliage._chunk_size = 32.0f;
        foliage._density_scale = 1.0f;
        ECS::FoliageLayerDesc layer{};
        layer._mesh = AssetSystem::Get().Load<Mesh>(saved_mesh._guid);
        layer._material = AssetSystem::Get().Load<Material>(saved_mat._guid);
        layer._submesh_index = 0u;
        layer._cull_distance = 160.0f;
        layer._fade_range = 20.0f;
        layer._shadow_cull_distance = 80.0f;
        layer._cast_shadow = true;
        const std::array<f32, 3> lod_transitions{0.12f, 0.04f, 0.0f};
        for (u32 lod_index = 0u; lod_index < 3u; ++lod_index)
        {
            ECS::FoliageLodDesc lod{};
            lod._mesh = layer._mesh;
            lod._material = layer._material;
            lod._submesh_index = 0u;
            lod._screen_relative_transition = lod_transitions[lod_index];
            lod._max_distance = 0.0f;
            lod._cast_shadow = true;
            layer._lods.push_back(std::move(lod));
        }
        foliage._layers.push_back(std::move(layer));

        Vector<ECS::FoliagePlacementInput> placements;
        placements.reserve(kFieldInstances);
        for (u32 row = 0u; row < kFieldRows; ++row)
        {
            for (u32 col = 0u; col < kFieldColumns; ++col)
            {
                ECS::FoliagePlacementInput p{};
                p._layer_index = 0u;
                p._position = Vector3f(-25.0f + static_cast<f32>(col) * (50.0f / static_cast<f32>(kFieldColumns - 1u)),
                                       0.0f,
                                       -4.0f + static_cast<f32>(row) * (104.0f / static_cast<f32>(kFieldRows - 1u)));
                p._scale = Vector3f(1.0f, 1.0f, 1.0f);
                p._yaw_rad = static_cast<f32>((col * 13u + row * 7u) % 628u) * 0.01f;
                p._seed = static_cast<f32>((col + row * 3u) % 100u) * 0.01f;
                placements.push_back(p);
            }
        }
        String build_error;
        Require(ECS::BuildFoliageChunks(foliage, placements, 32.0f, &build_error),
                "BuildFoliageChunks builds 100k GPU-driven foliage field: " + build_error);
        Require(foliage._instances.size() == kFieldInstances, "field contains exactly 100,000 instances");

        // M3.2 persistence: multi-LOD layer survives SceneAssetDocument round-trip.
        auto scene_doc = MakeRef<SceneAssetDocument>();
        String error;
        Require(EntitySerializer::BuildSceneDocument(*scene, *scene_doc, &error), "build multi-LOD scene document: " + error);
        bool found_lods = false;
        for (const auto &entity_doc : scene_doc->_entities)
        {
            if (!entity_doc._has_foliage_component)
                continue;
            const auto &layer_doc = entity_doc._foliage_component._layers.front();
            Require(layer_doc._lods.size() == 3u &&
                        std::abs(layer_doc._lods[0]._screen_relative_transition - 0.12f) < 1e-5f &&
                        std::abs(layer_doc._lods[1]._screen_relative_transition - 0.04f) < 1e-5f &&
                        layer_doc._lods[2]._screen_relative_transition == 0.0f,
                    "SceneDocument serializes all three Foliage LOD descriptors");
            found_lods = true;
        }
        Require(found_lods, "scene document contains FoliageComponent with LODs");
        const auto saved_scene = AssetSystem::Get().Authoring().CreateAndSave("project://Scenes/FoliageGpuDriven.almap", scene_doc);
        Require(saved_scene._success && !saved_scene._guid.IsEmpty(), "save multi-LOD scene");

        // Legacy .almap compatibility: remove _lods from the saved document JSON and reopen to verify LOD0 migration.
        const fs::path legacy_scene_path = output / "project" / "Assets" / "Scenes" / "FoliageLegacy.almap";
        {
            auto legacy_doc = MakeRef<SceneAssetDocument>();
            legacy_doc->_entities = scene_doc->_entities;
            legacy_doc->_scene_format_version = scene_doc->_scene_format_version;
            legacy_doc->_physics3d_collision = scene_doc->_physics3d_collision;
            legacy_doc->_header = scene_doc->_header;
            legacy_doc->_header._guid = Guid::Generate().ToString();
            legacy_doc->_header._asset_name = "FoliageLegacy";
            for (auto &entity_doc : legacy_doc->_entities)
            {
                if (!entity_doc._has_foliage_component)
                    continue;
                for (auto &layer_doc : entity_doc._foliage_component._layers)
                {
                    layer_doc._mesh_guid = layer_doc._lods.empty() ? String{} : layer_doc._lods.front()._mesh_guid;
                    layer_doc._material_guid = layer_doc._lods.empty() ? String{} : layer_doc._lods.front()._material_guid;
                    layer_doc._lods.clear();
                }
            }
            const auto saved_legacy = AssetSystem::Get().Authoring().CreateAndSave("project://Scenes/FoliageLegacy.almap", legacy_doc);
            Require(saved_legacy._success && !saved_legacy._guid.IsEmpty(), "save legacy (no _lods) scene document");
        }
        auto legacy_scene = SceneMgr::Get().OpenScene("project://Scenes/FoliageLegacy.almap");
        Require(legacy_scene != nullptr, "legacy scene without _lods opens");
        const auto &legacy_foliage_view = legacy_scene->GetRegister().View<ECS::FoliageComponent>();
        Require(legacy_foliage_view.size() == 1u && legacy_foliage_view[0]._layers.size() == 1u &&
                    legacy_foliage_view[0]._layers[0]._lods.size() == 1u &&
                    legacy_foliage_view[0]._layers[0]._lods[0]._mesh.GetGuid() == saved_mesh._guid &&
                    legacy_foliage_view[0]._layers[0]._lods[0]._material.GetGuid() == saved_mat._guid,
                "legacy .almap Foliage layer migrates to LOD0 in EntitySerializer");

        auto reopened = SceneMgr::Get().OpenScene("project://Scenes/FoliageGpuDriven.almap");
        Require(reopened != nullptr, "reopen GPU-driven scene");
        {
            const auto &reopened_foliage_view = reopened->GetRegister().View<ECS::FoliageComponent>();
            Require(reopened_foliage_view.size() == 1u && reopened_foliage_view[0]._layers.size() == 1u &&
                        reopened_foliage_view[0]._layers[0]._lods.size() == 3u &&
                        reopened_foliage_view[0]._instances.size() == kFieldInstances,
                    "reopened scene preserves 3 LODs and 100k instances");
        }

        RenderPipeline pipeline;
        RenderPipeline::Register(&pipeline);
        auto *renderer = pipeline.GetRenderer();
        Require(renderer != nullptr, "RenderPipeline exposes renderer");
        auto *foliage_renderer = renderer->GetFoliageRenderer();
        Require(foliage_renderer != nullptr && foliage_renderer->IsGpuDrivenEnabled(),
                "FoliageRenderer defaults to GPU-driven path");

        Camera cam(16.0f / 9.0f, 0.1f, 300.0f);
        auto target = RenderTexture::Create(kWidth, kHeight, "FoliageGpuDrivenTarget", ERenderTargetFormat::kDefaultHDR);
        cam.OutputSize(kWidth, kHeight);
        cam.TargetTexture(target.get());
        cam.SetLens(55.0f, 16.0f / 9.0f, 0.1f, 300.0f);
        cam.Position({0.0f, 2.0f, -8.0f});
        cam.SetLocalViewAxes({0.0f, -0.06f, 1.0f}, {0.0f, 1.0f, 0.0f});
        cam.RecalculateMatrix(true);
        cam._anti_aliasing = EAntiAliasing::kTAA;

        u64 last_view_id = 0u;
        const auto run_frame = [&]()
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            TimeMgr::Get().Tick(0.025f);
            cam.PrepareRenderFrame(GraphicsContext::Get().GetFrameCount(), renderer->GetTextureMipBias());
            auto captured_view_id = std::make_shared<u64>(0u);
            CaptureGraphCompletion completion = [captured_view_id](RDG::RenderGraph &, RDG::RGHandle, RenderPassContext &data)
            {
                *captured_view_id = data._view._view_id;
            };
            Require(pipeline.SubmitCapture(*reopened, cam, MakeCameraRenderRequest(), std::move(completion)) != 0u,
                    "queue foliage GPU-driven frame");
            app.LogicLoop();
            app.WaitForRender();
            pipeline.SetRenderThreadFramePending(false);
            if (*captured_view_id != 0u)
                last_view_id = *captured_view_id;
        };

        for (u32 warmup = 0u; warmup < 10u; ++warmup)
            run_frame();

        const FoliageViewStats gpu_view_stats = foliage_renderer->GetViewStats(last_view_id);
        Require(gpu_view_stats._gpu_driven && gpu_view_stats._indirect_buckets >= 3u,
                "M3 GPU-driven path schedules indirect buckets");
        std::cout << std::format("INFO gpu_view_stats total_chunks={} visible_chunks={} visible_instances={} buckets={}\n",
                                 gpu_view_stats._total_chunks, gpu_view_stats._visible_chunks,
                                 gpu_view_stats._visible_instances, gpu_view_stats._indirect_buckets);

        // LOD selection and indirect count aggregation without history HZB so the wall does not hide far LODs.
        foliage_renderer->SetHistoryHzbEnabled(false);
        run_frame();
        run_frame();
        FoliageViewGpuCullStats cull_no_hzb{};
        Vector<FoliageGpuBucketReadback> buckets_no_hzb;
        Require(foliage_renderer->ReadBackViewGpuStats(last_view_id, cull_no_hzb, &buckets_no_hzb),
                "read back main-view GPU cull stats without HZB");
        Require(cull_no_hzb._input_instances > 50000u && cull_no_hzb._visible_instances > 50000u,
                "GPU cull processes the large foliage field");
        Require(cull_no_hzb._hzb_culled == 0u, "HZB culling is disabled by toggle");
        Require(SumBucketInstances(buckets_no_hzb) == cull_no_hzb._visible_instances,
                "indirect bucket instance counts sum to GPU visible instances");
        std::array<u32, 4> lod_instances_no_hzb{};
        for (const auto &bucket : buckets_no_hzb)
        {
            if (bucket._lod_index < lod_instances_no_hzb.size())
                lod_instances_no_hzb[bucket._lod_index] += bucket._instance_count;
            Require(bucket._index_count == 12u && bucket._start_instance == bucket._visible_offset,
                    "indirect argument preserves mesh index count and compact visible slice offset");
        }
        Require(lod_instances_no_hzb[0] > 0u && lod_instances_no_hzb[2] > 0u,
                "multi-LOD selection populates near and far LOD buckets");
        std::cout << std::format("INFO no_hzb input={} visible={} frustum={} distance={} lod0={} lod1={} lod2={}\n",
                                 cull_no_hzb._input_instances, cull_no_hzb._visible_instances, cull_no_hzb._frustum_culled,
                                 cull_no_hzb._distance_culled, lod_instances_no_hzb[0], lod_instances_no_hzb[1],
                                 lod_instances_no_hzb[2]);

        // Historical HZB: static camera and wall produce a valid previous-frame HZB that occludes the far field.
        foliage_renderer->SetHistoryHzbEnabled(true);
        run_frame();
        run_frame();
        FoliageViewGpuCullStats cull_hzb{};
        Vector<FoliageGpuBucketReadback> buckets_hzb;
        Require(foliage_renderer->ReadBackViewGpuStats(last_view_id, cull_hzb, &buckets_hzb),
                "read back main-view GPU cull stats with history HZB");
        Require(cull_hzb._hzb_culled > 0u, "history HZB culls occluded instances");
        Require(cull_hzb._visible_instances < cull_no_hzb._visible_instances,
                "history HZB reduces visible instances behind the occluder wall");
        Require(SumBucketInstances(buckets_hzb) == cull_hzb._visible_instances,
                "HZB-culled indirect bucket counts match visible GPU count");
        std::cout << std::format("INFO with_hzb input={} visible={} hzb_culled={} frustum={} distance={}\n",
                                 cull_hzb._input_instances, cull_hzb._visible_instances, cull_hzb._hzb_culled,
                                 cull_hzb._frustum_culled, cull_hzb._distance_culled);

        // M1 CPU path coexistence toggle.
        foliage_renderer->SetGpuDrivenEnabled(false);
        run_frame();
        const FoliageViewStats cpu_view_stats = foliage_renderer->GetViewStats(last_view_id);
        Require(!cpu_view_stats._gpu_driven && cpu_view_stats._visible_instances > 0u,
                "disabling GPU driving switches back to M1 CPU chunk instanced draws");

        // M3.1 multi-command ExecuteIndirect API is compiled/linked and reachable; FoliageRenderer uses per-bucket
        // single-command indirect draws with an independent GPU-written argument buffer and no count-buffer dependency.
        Require(foliage_renderer->IsGpuDrivenEnabled() == false, "GPU-driven toggle is observable");

        RenderPipeline::Register(nullptr);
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

        WriteText(output / "FoliageGpuDrivenSmoke-report.json",
                  std::format("{{\"status\":\"PASS\",\"input_instances\":{},\"visible_no_hzb\":{},\"visible_with_hzb\":{},"
                              "\"hzb_culled\":{},\"lod0\":{},\"lod1\":{},\"lod2\":{},\"buckets\":{}}}\n",
                              cull_no_hzb._input_instances, cull_no_hzb._visible_instances, cull_hzb._visible_instances,
                              cull_hzb._hzb_culled, lod_instances_no_hzb[0], lod_instances_no_hzb[1],
                              lod_instances_no_hzb[2], cull_no_hzb._bucket_count));
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << "FoliageGpuDrivenSmoke FAILED: " << e.what() << '\n';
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
