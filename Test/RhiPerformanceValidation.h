#pragma once
#include "Framework/Common/ResourceMgr.h"
#include "RHI/DX12/D3DValidationFrame.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

namespace Ailu::Tests
{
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
            auto *asset = ResourceMgr::Get().CreateAsset(uri, scene, false);
            RequirePool(asset && ResourceMgr::Get().SaveAsset(asset), "Baseline scene save failed");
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
            FrameResourceManager::Get().NewFrame();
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
            context.EndFrame();
            end_frame();
            metrics.End();
            if (frame + 1u == warmup + samples)
            {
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
            }
            graph.EndFrame();
            FrameResourceManager::Get().FrameCleanup();
        }
        context.WaitForGpu();
        RequirePool(metrics.ErrorCount() == 0u, "Performance probe reported D3D12 validation errors");
#endif
    }
}// namespace Ailu::Tests
