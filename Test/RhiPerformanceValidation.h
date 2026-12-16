#pragma once
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "FrameResourceValidation.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "AssetHandlerFixture.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Window.h"
#include "RHI/DX12/D3DValidationFrame.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderConstants.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
#include <array>
#include <cmath>
#include <iostream>
#include <sstream>

namespace Ailu::Tests
{
    struct RenderCpuBenchmarkSceneDesc
    {
        String _case_id;
        String _scene_name;
        u32 _primitive_count = 1000u;
        u32 _material_count = 1u;
        u32 _geometry_class_count = 1u;
        u32 _visible_percent = 0u;
        u32 _dirty_percent = 0u;
        u32 _view_count = 1u;
        bool _split_multiview = false;
        u32 _seed = 17u;
        String _geometry_layout = "same";
        String _material_layout = "same";
    };

    inline String RenderCpuEntityGuid(u32 index)
    {
        return std::format("00000000-0000-4000-8000-{:012x}", static_cast<u64>(index) + 1u);
    }

    inline Guid RenderCpuAssetGuid(StringView asset_uri)
    {
        u64 hash = 14695981039346656037ull;
        for (const unsigned char character : asset_uri)
        {
            hash ^= character;
            hash *= 1099511628211ull;
        }
        return Guid(std::format("{:08x}-{:04x}-4{:03x}-8{:03x}-{:012x}", static_cast<u32>(hash >> 32u),
                                static_cast<u16>(hash >> 16u), static_cast<u16>(hash & 0xfffu),
                                static_cast<u16>((hash >> 12u) & 0xfffu), hash & 0xffffffffffffull));
    }

    inline Guid SaveRenderCpuFixtureAsset(const String &asset_uri, Ref<Object> object)
    {
        auto &resources = AssetSystem::Get();
        AssetRecord record;
        record._guid = RenderCpuAssetGuid(asset_uri);
        record._uri = asset_uri;
        record._type = object->GetType();
        record._name = object->Name();
        AssetSaveContext save;
        save._record = &record;
        save._snapshot = object;
        save._storage = &resources.Storage();
        save._database = &resources.Database();
        save._registry = &resources.GetAssetRegistry();
        save._system_path = AssetSystem::GetResSysPath(asset_uri);
        auto *handler = resources.FindAssetHandler(record._type);
        RequirePool(handler && Test::WriteFixtureDocument(save._system_path, handler->Save(save)), "CPU rendering fixture document save failed");
        RequirePool(resources.Authoring().RegisterDocument(asset_uri)._success, "CPU rendering fixture deterministic identity registration failed");
        const auto result = resources.Authoring().Create(asset_uri, std::move(object));
        RequirePool(result._success && result._guid == record._guid, "CPU rendering fixture publication preserves persisted deterministic identity");
        return result._guid;
    }

    inline bool ParseRenderCpuBenchmarkCase(StringView case_id, u32 seed, RenderCpuBenchmarkSceneDesc &desc)
    {
        Vector<String> fields;
        std::stringstream stream{String(case_id)};
        String field;
        while (std::getline(stream, field, '.')) fields.emplace_back(std::move(field));
        if (fields.size() < 4u || fields[0] != "render" || fields[1] != "cpu") return false;
        desc._case_id = String(case_id);
        desc._seed = seed;
        desc._scene_name = "CpuRender_";
        for (u32 index = 2u; index < fields.size(); ++index)
        {
            if (index != 2u) desc._scene_name += "_";
            desc._scene_name += fields[index];
        }
        const String &family = fields[2];
        if (family == "prepare" && (fields.size() == 4u || fields.size() == 5u))
        {
            if (fields[3] == "1k") desc._primitive_count = 1000u;
            else if (fields[3] == "4k") desc._primitive_count = 4000u;
            else if (fields[3] == "16k") desc._primitive_count = 16000u;
            else if (fields[3] == "64k") desc._primitive_count = 64000u;
            else return false;
            if (fields.size() == 5u)
            {
                if (fields[4] == "material16") desc._material_count = 16u;
                else if (fields[4] == "material128") desc._material_count = 128u;
                else return false;
                desc._material_layout = fields[4];
            }
        }
        else if (family == "prepare_dirty" && fields.size() == 4u)
        {
            desc._primitive_count = 16000u;
            desc._visible_percent = 0u;
            if (fields[3] == "0") desc._dirty_percent = 0u;
            else if (fields[3] == "1") desc._dirty_percent = 1u;
            else if (fields[3] == "10") desc._dirty_percent = 10u;
            else if (fields[3] == "100") desc._dirty_percent = 100u;
            else return false;
        }
        else if (family == "culling" && fields.size() == 5u)
        {
            if (fields[3] == "4k") desc._primitive_count = 4000u;
            else if (fields[3] == "16k") desc._primitive_count = 16000u;
            else if (fields[3] == "64k") desc._primitive_count = 64000u;
            else return false;
            if (fields[4] == "1" || fields[4] == "10" || fields[4] == "50" || fields[4] == "100")
                desc._visible_percent = static_cast<u32>(std::stoul(fields[4]));
            else return false;
        }
        else if (family == "submission" && fields.size() == 5u)
        {
            if (fields[3] == "1k") desc._primitive_count = 1000u;
            else if (fields[3] == "4k") desc._primitive_count = 4000u;
            else if (fields[3] == "8k") desc._primitive_count = 8000u;
            else return false;
            desc._visible_percent = 100u;
            desc._material_layout = fields[4];
            desc._geometry_layout = fields[4];
            if (fields[4] == "same")
            {
                desc._material_count = 1u;
                desc._geometry_class_count = 1u;
            }
            else if (fields[4] == "material16")
            {
                desc._material_count = 16u;
                desc._geometry_layout = "same";
            }
            else if (fields[4] == "geometry4")
            {
                desc._geometry_class_count = 4u;
                desc._material_layout = "same";
            }
            else if (fields[4] == "mixed")
            {
                desc._material_count = 16u;
                desc._geometry_class_count = 4u;
            }
            else return false;
        }
        else if (family == "multiview" && fields.size() == 4u)
        {
            if (fields[3] != "1" && fields[3] != "2") return false;
            desc._primitive_count = 16000u;
            desc._visible_percent = 100u;
            desc._view_count = static_cast<u32>(std::stoul(fields[3]));
            desc._split_multiview = true;
        }
        else
            return false;
        return desc._primitive_count > 0u && desc._primitive_count <= Render::RenderConstants::kMaxScenePrimitiveCount;
    }

    inline Ref<Render::Mesh> RenderCpuGeometry(u32 index)
    {
        using namespace Render;
        const std::array<std::weak_ptr<Mesh>, 4u> meshes{Mesh::s_cube, Mesh::s_sphere, Mesh::s_plane, Mesh::s_capsule};
        Ref<Mesh> mesh = meshes[index % meshes.size()].lock();
        RequirePool(mesh && mesh->SubmeshCount() == 1u, "CPU rendering fixture requires built-in one-submesh geometry");
        return mesh;
    }

    inline void CreateRenderCpuBenchmarkScene(const std::filesystem::path &directory, StringView case_id, u32 seed)
    {
        using namespace Render;
        RenderCpuBenchmarkSceneDesc desc;
        RequirePool(ParseRenderCpuBenchmarkCase(case_id, seed, desc), "Unknown CPU rendering benchmark case");
        RequirePool(desc._primitive_count <= Render::RenderConstants::kMaxScenePrimitiveCount, "CPU rendering fixture exceeds the scene primitive cap");
        const u32 visible_count = desc._primitive_count * desc._visible_percent / 100u;
        const u32 second_view_visible_count = desc._split_multiview ? desc._primitive_count / 2u : visible_count;
        const u32 expected_visible_total = visible_count + (desc._view_count > 1u ? second_view_visible_count : 0u);
        const u32 dirty_count = desc._primitive_count * desc._dirty_percent / 100u;
        std::filesystem::create_directories(directory / "Assets/Scenes");
        std::filesystem::create_directories(directory / "Assets/Materials/CPU_Rendering_Benchmark");
        auto scene = MakeRef<SceneManagement::Scene>(desc._scene_name, false);
        auto &registry = scene->GetRegister();
        const auto camera_entity = scene->AddObject("CpuBenchmarkCamera", Guid(RenderCpuEntityGuid(desc._primitive_count)), true);
        auto &camera = registry.AddComponent<ECS::CCamera>(camera_entity)._camera;
        camera.Position({0.f, 3.f, -10.f});
        camera.LookTo({0.f, 0.f, 1.f}, {0.f, 1.f, 0.f});
        camera.SetLens(60.f, 704.f / 384.f, .1f, 100.f);
        registry.GetComponent<ECS::TransformComponent>(camera_entity)->SetLocalPosition({0.f, 3.f, -10.f});

        Vector<Ref<Material>> materials;
        materials.reserve(desc._material_count);
        for (u32 index = 0u; index < desc._material_count; ++index)
        {
            auto material = Material::CreateStandard(std::format("CpuRender_{}_Material_{}", desc._scene_name, index));
            RequirePool(material != nullptr, "CPU rendering fixture standard material creation failed");
            if (desc._material_count > 1u)
            {
                const f32 red = static_cast<f32>((index * 37u) % 251u) / 250.f;
                const f32 green = static_cast<f32>((index * 71u) % 251u) / 250.f;
                const f32 blue = static_cast<f32>((index * 113u) % 251u) / 250.f;
                material->SetVector("_AlbedoValue", Vector4f(red, green, blue, 1.f));
            }
            const String material_uri = std::format("project://Materials/CPU_Rendering_Benchmark/{}_Material_{}.alasset", desc._scene_name, index);
            RequirePool(!SaveRenderCpuFixtureAsset(material_uri, material).IsEmpty(), "CPU rendering fixture material save failed");
            materials.emplace_back(std::move(material));
        }

        for (u32 index = 0u; index < desc._primitive_count; ++index)
        {
            const auto entity = scene->AddObject(std::format("CpuPrimitive_{:06}", index), Guid(RenderCpuEntityGuid(index)), true);
            auto &mesh_component = registry.AddComponent<ECS::StaticMeshComponent>(entity);
            const u32 geometry_index = desc._geometry_class_count == 1u ? 0u
                                       : desc._geometry_layout == "mixed" ? (index / desc._material_count) % desc._geometry_class_count
                                                                           : index % desc._geometry_class_count;
            mesh_component._p_mesh = RenderCpuGeometry(geometry_index);
            mesh_component._transformed_aabbs.resize(mesh_component._p_mesh->SubmeshCount() + 1u);
            mesh_component._p_mats.emplace_back(materials[desc._material_count == 1u ? 0u : index % desc._material_count]);
            auto *transform = registry.GetComponent<ECS::TransformComponent>(entity);
            const bool visible = index < visible_count;
            Vector3f position;
            if (visible)
            {
                const u32 group_index = desc._split_multiview && index >= second_view_visible_count ? 1u : 0u;
                const u32 group_start = group_index == 1u ? second_view_visible_count : 0u;
                const u32 group_count = desc._split_multiview ? second_view_visible_count : visible_count;
                const u32 grid_width = static_cast<u32>(std::ceil(std::sqrt(static_cast<f64>(group_count))));
                const u32 local_index = index - group_start;
                const u32 grid_x = local_index % std::max(grid_width, 1u);
                const u32 grid_y = local_index / std::max(grid_width, 1u);
                const f32 group_center_x = desc._split_multiview ? (group_index == 0u ? -5.f : 5.f) : 0.f;
                position = {group_center_x + static_cast<f32>(grid_x) * .035f - static_cast<f32>(grid_width) * .0175f,
                            static_cast<f32>(grid_y) * .035f - static_cast<f32>(grid_width) * .0175f + 3.f, 0.f};
            }
            else
                position = {10000.f + static_cast<f32>(index % 64u), 3.f + static_cast<f32>(index / 64u), 0.f};
            transform->SetLocalPosition(position);
            transform->SetLocalScale({.025f, .025f, .025f});
        }
        const auto light_entity = scene->AddObject("CpuBenchmarkSun", Guid(RenderCpuEntityGuid(desc._primitive_count + 1u)), true);
        auto &light = registry.AddComponent<ECS::LightComponent>(light_entity);
        light._type = ECS::ELightType::kDirectional;
        light._light = {};
        light._light._light_color = Color(1.f, .95f, .9f, 1.f);
        light._light._light_dir = Vector4f(0.f, -1.f, .3f, 0.f);
        light._light._intensity = 1000.f;
        light._light._intensity_unit = ECS::ELightIntensityUnit::kLux;
        light._shadow = {};
        light._shadow._is_cast_shadow = false;
        scene->MarkStructureChanged();

        const String scene_uri = std::format("project://Scenes/{}.almap", desc._scene_name);
        auto scene_document = MakeRef<SceneAssetDocument>();
        String scene_doc_error;
        RequirePool(SceneManagement::EntitySerializer::BuildSceneDocument(*scene, *scene_document, &scene_doc_error, false),
                    "CPU rendering fixture scene capture failed");
        RequirePool(!SaveRenderCpuFixtureAsset(scene_uri, std::move(scene_document)).IsEmpty(), "CPU rendering fixture scene save failed");
        RequirePool(AssetSystem::Get().Authoring().SaveDatabase(EAssetDomain::kProject), "CPU rendering fixture asset database save failed");

        const auto manifest_path = directory / "Assets/Scenes" / (desc._scene_name + ".scene-fixture.json");
        std::ofstream manifest(manifest_path, std::ios::binary | std::ios::trunc);
        RequirePool(manifest.good(), "CPU rendering fixture manifest could not be opened");
        manifest << "{\"case_id\":\"" << desc._case_id << "\",\"version\":1,\"seed\":" << desc._seed
                 << ",\"scene_name\":\"" << desc._scene_name << "\",\"entity_count\":" << desc._primitive_count + 2u
                 << ",\"primitive_entity_count\":" << desc._primitive_count << ",\"primitive_count\":" << desc._primitive_count
                 << ",\"material_count\":" << desc._material_count << ",\"geometry_class_count\":" << desc._geometry_class_count
                 << ",\"geometry_layout\":\"" << desc._geometry_layout << "\",\"material_layout\":\"" << desc._material_layout
                 << "\",\"visible_percent\":" << desc._visible_percent << ",\"expected_visible_primitive_count\":" << visible_count
                 << ",\"expected_visible_primitive_count_total\":" << expected_visible_total
                 << ",\"expected_visible_primitive_counts\":[";
        for (u32 index = 0u; index < desc._view_count; ++index)
            manifest << (index == 0u ? "" : ",") << (index == 1u ? second_view_visible_count : visible_count);
        manifest << "],\"dirty_percent\":" << desc._dirty_percent << ",\"dirty_entity_count\":" << dirty_count
                 << ",\"dirty_entity_guid_start\":\"" << RenderCpuEntityGuid(0u) << "\",\"dirty_entity_ids\":[";
        for (u32 index = 0u; index < dirty_count; ++index) manifest << (index == 0u ? "" : ",") << "\"" << RenderCpuEntityGuid(index) << "\"";
        manifest << "],\"view_count\":" << desc._view_count
                 << ",\"camera_pose\":{\"position\":[0,3,-10],\"forward\":[0,0,1],\"fov_y\":60,\"near\":0.1,\"far\":100}"
                    ",\"view_camera_poses\":[{\"position\":[0,3,-10],\"forward\":[0,0,1],\"fov_y\":60,\"near\":0.1,\"far\":100}";
        if (desc._view_count > 1u)
            manifest << ",{\"position\":[9.5,3,-10],\"forward\":[0,0,1],\"fov_y\":60,\"near\":0.1,\"far\":100}";
        manifest << "],\"render_width\":704,\"render_height\":384,\"shadow_pass_expected\":true}\n";
        RequirePool(manifest.good(), "CPU rendering fixture manifest write failed");
        std::cout << "[CPU_RENDER_FIXTURE] gpu_drain begin" << std::endl;
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        std::cout << "[CPU_RENDER_FIXTURE] gpu_drain end" << std::endl;
    }

    inline void CreatePerformanceScenes(const std::filesystem::path &directory)
    {
        using namespace Render;
        std::filesystem::create_directories(directory / "Assets/Scenes");
        for (const bool populated: {false, true})
        {
            auto scene = MakeRef<SceneManagement::Scene>(populated ? "M0 Baseline 3D" : "M0 Empty Editor", false);
            auto &registry = scene->GetRegister();
            const auto camera_entity = scene->AddObject("BaselineCamera");
            auto &camera = registry.AddComponent<ECS::CCamera>(camera_entity)._camera;
            camera.Position({0.f, 3.f, -10.f});
            camera.LookTo({0.f, -.15f, 1.f}, {0.f, 1.f, 0.f});
            camera.SetLens(60.f, 16.f / 9.f, .1f, 100.f);
            registry.GetComponent<ECS::TransformComponent>(camera_entity)->SetLocalPosition({0.f, 3.f, -10.f});
            if (populated)
            {
                auto mesh = Mesh::s_cube.lock();
                auto material = Material::s_standard_defered_lit.lock();
                RequirePool(mesh && material, "Baseline built-in mesh/material unavailable");
                for (u32 index = 0u; index < 9u; ++index)
                {
                    const auto entity = scene->AddObject(mesh, material);
                    registry.GetComponent<ECS::TransformComponent>(entity)->SetLocalPosition({float(index % 3u) * 2.f - 2.f, 0.f, float(index / 3u) * 2.f});
                }
                const auto light_entity = scene->AddObject("BaselineSun");
                auto &light = registry.AddComponent<ECS::LightComponent>(light_entity);
                light._type = ECS::ELightType::kDirectional;
                light._light = {};
                light._light._light_color = Color(1.f, .95f, .9f, 1.f);
                light._light._light_dir = Vector4f(0.f, -1.f, .3f, 0.f);
                light._light._intensity = 1000.f;
                light._light._intensity_unit = ECS::ELightIntensityUnit::kLux;
                light._shadow = {};
            }
            const String uri = populated ? "project://Scenes/Baseline3D.almap" : "project://Scenes/EmptyEditor.almap";
            auto scene_document = MakeRef<SceneAssetDocument>();
            String scene_doc_error;
            RequirePool(SceneManagement::EntitySerializer::BuildSceneDocument(*scene, *scene_document, &scene_doc_error, false),
                        "Baseline scene capture failed");
            const auto asset = AssetSystem::Get().Authoring().CreateAndSave(uri, std::move(scene_document));
            RequirePool(asset._success, "Baseline scene save failed");
        }
        std::ofstream(directory / "scene-fixture.json")
                << "{\"empty\":\"project://Scenes/EmptyEditor.almap\","
                   "\"populated\":\"project://Scenes/Baseline3D.almap\",\"mesh_entities\":9,\"directional_lights\":1}\n";
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
    }

    inline void RunComputePerformance(u32 seed, u32 samples, u32 warmup, bool statistics_enabled, bool resize, const std::filesystem::path &directory,
                                      std::function<void()> begin_frame, std::function<void()> end_frame)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto shader = ComputeShader::Create((std::filesystem::path(Application::GetWorkingPath()) / "RhiValidation.hlsl").wstring());
        RequirePool(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "Compute performance shader compile failed");
        const auto fill = shader->FindKernel("Fill"), consume = shader->FindKernel("Consume");
        constexpr u32 kConsumePasses = 64u;
        std::ofstream(directory / "performance-settings.json")
                << "{\"case_id\":\"" << (resize ? "PERF-RESIZE" : "PERF-COMPUTE") << "\",\"warmup\":" << warmup << ",\"samples\":" << samples
                << ",\"width\":320,\"height\":180,\"passes\":65,\"seed\":" << seed << ",\"resize\":" << (resize ? "true" : "false")
                << ",\"statistics_enabled\":" << (statistics_enabled ? "true" : "false")
                << ",\"cpu_scope\":\"isolated RG frame recording and submission; excludes probe snapshot/readback wait and graph teardown\","
                   "\"gpu_scope\":\"queue elapsed timestamp interval, including idle gaps; not GPU busy sum\"}\n";
        D3DValidationFrame metrics(directory / "frame-metrics.csv", statistics_enabled);
        for (u32 frame = 0u; frame < warmup + samples; ++frame)
        {
            metrics.Begin(frame, frame < warmup);
            begin_frame();
            const u16 width = resize && frame % 2u ? 257u : 320u, height = resize && frame % 2u ? 137u : 180u;
            if (resize)
            {
                context.ResizeSwapChain(Application::Get().GetWindow().GetNativeWindowPtr(), width, height);
                context.ApplyPendingSwapChainResizes();
            }
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            RDG::RenderGraph graph;
            graph.CreateResource(TextureDesc(1u, 1u, ERenderTargetFormat::kRGBAFloat), "Reserved");
            TextureDesc texture_desc(width, height, ERenderTargetFormat::kRGBAFloat);
            texture_desc._is_random_access = true;
            texture_desc._is_linear = true;
            auto source = graph.CreateResource(texture_desc, "Performance source"), output = graph.CreateResource(texture_desc, "Performance output");
            graph.AddPass(
                    "Performance Fill", RDG::PassDesc(RDG::EPassType::kCompute),
                    [&](RDG::RenderGraphBuilder &builder) { source = builder.Write(source, EResourceUsage::kWriteUAV); },
                    [&, source, frame](RDG::RenderGraph &rg, CommandBuffer *cmd, const RenderPassContext &)
                    {
                        shader->SetInt("_Width", width);
                        shader->SetInt("_Height", height);
                        shader->SetInt("_Seed", seed % 251u);
                        shader->SetInt("_Iteration", frame);
                        shader->SetTexture(fill, "_Output", rg.Resolve<Texture>(source));
                        cmd->Dispatch(shader.get(), fill, (width + 7u) / 8u, (height + 7u) / 8u, 1u);
                    });
            for (u32 pass = 0u; pass < kConsumePasses; ++pass)
                graph.AddPass(
                        std::format("Performance Consume {}", pass), RDG::PassDesc(RDG::EPassType::kCompute),
                        [&](RDG::RenderGraphBuilder &builder)
                        {
                            builder.Read(source, EResourceUsage::kReadSRV);
                            output = builder.WriteAfter(output, EResourceUsage::kWriteUAV);
                        },
                        [&, source, output](RDG::RenderGraph &rg, CommandBuffer *cmd, const RenderPassContext &)
                        {
                            auto *target = rg.Resolve<Texture>(output);
                            cmd->UavBarrier(target);
                            shader->SetTexture(consume, "_Input", rg.Resolve<Texture>(source));
                            shader->SetTexture(consume, "_Output", target);
                            cmd->Dispatch(shader.get(), consume, (width + 7u) / 8u, (height + 7u) / 8u, 1u);
                        });
            RequirePool(graph.Compile() && graph.GetCompileStats()._compiled_pass_count == kConsumePasses + 1u,
                        "Compute performance graph compile/pass count failed");
            RenderPassContext rendering{};
            rendering._view._width = width;
            rendering._view._height = height;
            graph.Execute(context, rendering);
            const bool capture_golden = frame + 1u == warmup + samples;
            if (!capture_golden)
                graph.EndFrame();
            context.EndFrame();
            end_frame();
            metrics.End();
            if (capture_golden)
            {
                // Preserve the measured terminal boundary; the held output lease returns in its final readback epoch.
                Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
                auto capture = CommandBufferPool::Get("Performance golden capture");
                ImageCaptureSequenceDesc sequence;
                sequence._output_directory = (directory / "golden").wstring();
                const auto session = ImageCaptureService::CaptureOnce(*capture, graph.Resolve<Texture>(output), {}, sequence);
                context.ExecuteCommandBufferSync(capture);
                context.WaitForGpu();
                CommandBufferPool::Release(capture);
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                for (;;)
                {
                    ImageCaptureService::Tick();
                    const auto status = ImageCaptureService::GetStatus(session);
                    RequirePool(status._state != EImageCaptureState::kFailed, "Performance golden capture failed");
                    if (status._state == EImageCaptureState::kCompleted) break;
                    RequirePool(std::chrono::steady_clock::now() < deadline, "Performance capture timeout");
                    std::this_thread::yield();
                }
                graph.EndFrame();
                context.EndFrame();
            }
            FrameResourceManager::Get().FrameCleanup();
        }
        context.WaitForGpu();
        RequirePool(metrics.ErrorCount() == 0u, "Performance probe reported D3D12 validation errors");
#endif
    }
}// namespace Ailu::Tests
