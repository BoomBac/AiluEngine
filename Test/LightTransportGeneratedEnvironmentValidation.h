#include "Render/Features/CommonPasses.h"
#pragma once
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Color.h"

#include "Framework/Common/AssetSystem.h"
#include "Render/Environment.h"
#include "Render/RenderingData.h"
#include "Render/LightTransport/CpuTextureSnapshotAdapter.h"
#include "Render/LightTransport/CpuEnvironmentSnapshot.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"

#include <cmath>
#include <fstream>
#include <functional>

namespace Ailu::Tests
{
    inline void RunGeneratedEnvironmentSnapshotValidation(Application &app, const std::filesystem::path &directory,
                                                          const std::function<void(bool, const char *)> &check)
    {
        using namespace Render;
        namespace LT = Ailu::Render::LightTransport;
        auto &context = GraphicsContext::Get();
        const auto drain = [&]
        {
            context.EndFrame();
            context.WaitForGpu();
        };

        // Independent face labels also exercise D3D12 row padding: each four-pixel R11G11B10 row is only 16 bytes.
        const std::array<Color, 6> face_colors{{Color(1, 0, 0, 1), Color(0, 1, 0, 1), Color(0, 0, 1, 1),
                                               Color(1, 1, 0, 1), Color(0, 1, 1, 1), Color(1, 0, 1, 1)}};
        auto face_cube = RenderTexture::Create(4u, "L005 labelled native cube", ERenderTargetFormat::kDefaultHDR, false, true, false);
        auto labels = CommandBufferPool::Get("L005 independent cube face labels");
        for (u16 face = 0u; face < 6u; ++face)
        {
            const auto view = face_cube->CalculateViewIndex(Texture::ETextureViewType::kRTV, static_cast<ECubemapFace>(face + 1u), 0u, 0u);
            labels->SetRenderTarget(face_cube.get(), view);
            labels->ClearRenderTarget(face_colors[face]);
        }
        context.ExecuteCommandBufferSync(labels);
        CommandBufferPool::Release(labels);
        context.WaitForGpu();
        LT::CpuEnvironmentSnapshot labelled_snapshot;
        String labelled_error;
        check(LT::BuildCpuEnvironmentSnapshot(*face_cube, labelled_snapshot, labelled_error, 4u),
              "generated-environment-independent-native-labelled-cube-extracts");
        bool face_labels_match = true;
        for (u32 face = 0u; face < 6u; ++face)
            for (const auto &texel : labelled_snapshot._faces[face]._texels)
                face_labels_match &= texel.x == face_colors[face].r && texel.y == face_colors[face].g && texel.z == face_colors[face].b;
        check(face_labels_match, "generated-environment-native-face-order-and-padded-row-compaction-match-independent-colors");
        face_cube.reset();

        // Generate the production latlong -> cube route from owned, deliberately nonuniform source pixels.
        constexpr u16 kLatlongWidth = 8u;
        constexpr u16 kLatlongHeight = 4u;
        Vector<u8> latlong_pixels(size_t(kLatlongWidth) * kLatlongHeight * 4u);
        for (u16 y = 0u; y < kLatlongHeight; ++y)
        {
            for (u16 x = 0u; x < kLatlongWidth; ++x)
            {
                const size_t offset = (size_t(y) * kLatlongWidth + x) * 4u;
                latlong_pixels[offset + 0u] = static_cast<u8>(32u + x * 24u);
                latlong_pixels[offset + 1u] = static_cast<u8>(24u + y * 56u);
                latlong_pixels[offset + 2u] = static_cast<u8>(((x + y) & 1u) != 0u ? 224u : 40u);
                latlong_pixels[offset + 3u] = 255u;
            }
        }
        auto latlong = Texture2D::Create(kLatlongWidth, kLatlongHeight, ETextureFormat::kRGBA32, false, false);
        check(latlong != nullptr, "generated-environment-latlong-texture-created");
        latlong->SetPixelData(latlong_pixels.data(), 0u);
        context.CreateResourceSync(latlong.get());
        drain();

        auto latlong_generation = MakeScope<CubeMapGenPass>(latlong.get(), 32u);
        RenderPassContext latlong_data{};
        latlong_data._view._width = latlong_data._view._height = 32u;
        {
            RDG::RenderGraph graph;
            latlong_generation->OnRecordRenderGraph(graph, latlong_data);
            check(graph.Compile(), "generated-environment-latlong-production-rendergraph-compiles");
            graph.Execute(context, latlong_data);
            drain();
            graph.EndFrame();
        }
        check(latlong_generation->_src_cubemap != nullptr, "generated-environment-latlong-production-cubemap-created");

        LT::CpuEnvironmentSnapshot latlong_snapshot;
        String error;
        check(LT::BuildCpuEnvironmentSnapshot(*latlong_generation->_src_cubemap, latlong_snapshot, error, 32u, 0.0f, 1.0f),
              "generated-environment-latlong-cube-readback-builds-owned-cpu-snapshot");
        if (!error.empty())
            std::ofstream(directory / "generated-environment-latlong-error.txt") << error;
        check(LT::ValidateCpuEnvironmentSnapshot(latlong_snapshot) && latlong_snapshot._faces.front()._width == 32u &&
                  latlong_snapshot._cdf.size() == 6u * 32u * 32u,
              "generated-environment-latlong-snapshot-has-six-valid-faces-and-complete-cdf");
        float3 first_direction(1.0f, 0.0f, 0.0f);
        float3 last_direction(-1.0f, 0.0f, 0.0f);
        const float3 first_radiance = LT::EvaluateCpuEnvironment(latlong_snapshot, first_direction);
        const float3 last_radiance = LT::EvaluateCpuEnvironment(latlong_snapshot, last_direction);
        check(std::isfinite(first_radiance.x) && std::isfinite(last_radiance.x) &&
                  (std::abs(first_radiance.x - last_radiance.x) > 0.01f ||
                   std::abs(first_radiance.y - last_radiance.y) > 0.01f ||
                   std::abs(first_radiance.z - last_radiance.z) > 0.01f),
              "generated-environment-latlong-snapshot-retains-directional-color-variation");

        // Runtime extraction must copy raw sky pixels and apply runtime rotation/intensity in the sampler only.
        EnvironmentRuntimeData runtime{};
        runtime._sky_cubemap = latlong_generation->_src_cubemap;
        runtime._rotation = 0.73f;
        runtime._intensity = 2.25f;
        LT::CpuEnvironmentSnapshot runtime_snapshot;
        check(LT::BuildCpuEnvironmentSnapshot(runtime, runtime_snapshot, error, 32u),
              "generated-environment-runtime-extracts-sky-cube-with-runtime-transform");
        bool raw_faces_equal = true;
        for (size_t face_index = 0u; face_index < latlong_snapshot._faces.size(); ++face_index)
        {
            const auto &raw_texels = latlong_snapshot._faces[face_index]._texels;
            const auto &runtime_texels = runtime_snapshot._faces[face_index]._texels;
            raw_faces_equal &= raw_texels.size() == runtime_texels.size();
            for (size_t texel_index = 0u; texel_index < std::min(raw_texels.size(), runtime_texels.size()); ++texel_index)
                raw_faces_equal &= std::abs(raw_texels[texel_index].x - runtime_texels[texel_index].x) < 1e-6f &&
                                   std::abs(raw_texels[texel_index].y - runtime_texels[texel_index].y) < 1e-6f &&
                                   std::abs(raw_texels[texel_index].z - runtime_texels[texel_index].z) < 1e-6f;
        }
        check(raw_faces_equal && std::abs(runtime_snapshot._rotation - runtime._rotation) < 1e-6f &&
                  std::abs(runtime_snapshot._intensity - runtime._intensity) < 1e-6f,
              "generated-environment-runtime-keeps-raw-faces-and-defers-rotation-intensity-to-evaluation");
        const float3 probe_direction(0.31f, 0.77f, -0.55f);
        const float3 runtime_radiance = LT::EvaluateCpuEnvironment(runtime_snapshot, probe_direction);
        const float3 unrotated_direction = LT::RotateEnvironmentDirection(LT::LT_Normalize(probe_direction), runtime._rotation);
        const float3 expected_radiance = LT::SampleCpuEnvironmentCube(latlong_snapshot, unrotated_direction) * runtime._intensity;
        check(std::abs(runtime_radiance.x - expected_radiance.x) < 1e-5f &&
                  std::abs(runtime_radiance.y - expected_radiance.y) < 1e-5f &&
                  std::abs(runtime_radiance.z - expected_radiance.z) < 1e-5f,
              "generated-environment-runtime-rotation-and-intensity-apply-exactly-once");
        const float pdf = LT::PdfCpuEnvironment(runtime_snapshot, probe_direction);
        check(std::isfinite(pdf) && pdf > 0.0f, "generated-environment-runtime-cdf-pdf-is-finite-and-positive");

        // Construct an actual EnvironmentSystem procedural source. Its LUT and cubemap producer are the production passes.
        LT::CpuEnvironmentSnapshot procedural_snapshot;
        {
            auto scene = MakeRef<SceneManagement::Scene>("LightTransportGeneratedEnvironment", false);
            auto environment_entity = scene->AddObject("GeneratedEnvironment");
            auto &environment_component = scene->GetRegister().AddComponent<ECS::EnvironmentComponent>(environment_entity);
            environment_component._intensity = 1.6f;
            environment_component._rotation = -0.41f;
            auto light_entity = scene->AddObject("GeneratedEnvironmentSun");
            auto &light = scene->GetRegister().AddComponent<ECS::LightComponent>(light_entity);
            light._type = ECS::ELightType::kDirectional;
            light._light._light_dir = Vector4f(0.2f, -0.9f, 0.1f, 0.0f);

            EnvironmentSystem environment_system;
            environment_system.Update(*scene, 0u);
            RenderPassContext data{};
            data._scene_data._environment = &environment_system.Runtime();
            data._scene_data._mainlight_world_position = Vector4f(0.2f, -0.9f, 0.1f, 0.0f);
            data._view._width = data._view._height = 512u;
            RDG::RenderGraph graph;
            environment_system.RecordRenderGraph(graph, data);
            check(graph.Compile(), "generated-environment-procedural-production-lut-and-cubemap-graph-compiles");
            graph.Execute(context, data);
            drain();
            graph.EndFrame();
            EnvironmentRuntimeData procedural_runtime = environment_system.Runtime();
            check(procedural_runtime._sky_cubemap != nullptr && procedural_runtime._sky_view_lut != nullptr &&
                      procedural_runtime._transmittance_lut != nullptr && procedural_runtime._mult_scatter_lut != nullptr,
                  "generated-environment-procedural-source-contains-production-luts-and-cubemap");
            check(LT::BuildCpuEnvironmentSnapshot(procedural_runtime, procedural_snapshot, error, 32u),
                  "generated-environment-procedural-production-cubemap-readbacks-to-cpu");
            if (!error.empty())
                std::ofstream(directory / "generated-environment-procedural-error.txt") << error;
            procedural_runtime._sky_cubemap.reset();
        }
        check(LT::ValidateCpuEnvironmentSnapshot(procedural_snapshot) && procedural_snapshot._faces.front()._width == 512u,
              "generated-environment-procedural-snapshot-owns-production-resolution-faces-after-runtime-owner-destruction");
        bool procedural_has_energy = false;
        for (const auto &face : procedural_snapshot._faces)
            for (const auto &texel : face._texels)
                procedural_has_energy |= texel.x > 0.0f || texel.y > 0.0f || texel.z > 0.0f;
        check(procedural_has_energy, "generated-environment-procedural-production-luts-produce-nonblack-radiance");
        const auto procedural_sample = LT::SampleCpuEnvironment(procedural_snapshot, 0.37f, float2(0.23f, 0.81f));
        check(procedural_sample._valid && std::isfinite(procedural_sample._pdf) && procedural_sample._pdf > 0.0f,
              "generated-environment-procedural-snapshot-supports-cdf-sampling-after-owner-destruction");

        // The Engine fallback is a defined black cube; missing CPU/GPU sources must never masquerade as that fallback.
        auto empty_texture_scene = MakeRef<SceneManagement::Scene>("LightTransportGeneratedEnvironmentFallback", false);
        auto fallback_entity = empty_texture_scene->AddObject("MissingTextureEnvironment");
        auto &fallback_component = empty_texture_scene->GetRegister().AddComponent<ECS::EnvironmentComponent>(fallback_entity);
        fallback_component._source = ECS::EEnvironmentSource::kTexture;
        EnvironmentSystem fallback_system;
        fallback_system.Update(*empty_texture_scene, 0u);
        const auto fallback_runtime = fallback_system.Runtime();
        LT::CpuEnvironmentSnapshot fallback_snapshot;
        check(fallback_runtime._sky_cubemap != nullptr &&
                  LT::BuildCpuEnvironmentSnapshot(fallback_runtime, fallback_snapshot, error, 16u),
              "generated-environment-explicit-engine-fallback-is-cpu-readable");
        bool fallback_is_black = LT::ValidateCpuEnvironmentSnapshot(fallback_snapshot);
        for (const auto &face : fallback_snapshot._faces)
            for (const auto &texel : face._texels)
                fallback_is_black &= texel.x == 0.0f && texel.y == 0.0f && texel.z == 0.0f;
        check(fallback_is_black, "generated-environment-explicit-engine-fallback-all-six-faces-are-defined-black");

        // Failed extraction is transactional and rejects a non-cubemap runtime resource.
        EnvironmentRuntimeData invalid_runtime{};
        invalid_runtime._sky_cubemap = latlong;
        const auto old_rotation = runtime_snapshot._rotation;
        check(!LT::BuildCpuEnvironmentSnapshot(invalid_runtime, runtime_snapshot, error, 32u) &&
                  runtime_snapshot._rotation == old_rotation && LT::ValidateCpuEnvironmentSnapshot(runtime_snapshot),
              "generated-environment-invalid-source-fails-without-replacing-previous-snapshot");
        check(!error.empty(), "generated-environment-invalid-source-reports-error");

        // Read the same graph resource again after the adapter copied its faces; sampling and graph use stay independent.
        const auto preserved_radiance = LT::EvaluateCpuEnvironment(runtime_snapshot, probe_direction);
        {
            RDG::RenderGraph graph;
            RenderPassContext data{};
            data._view._width = data._view._height = 32u;
            latlong_generation->OnRecordRenderGraph(graph, data);
            check(graph.Compile(), "generated-environment-rendergraph-can-reuse-cube-after-cpu-readback");
            graph.Execute(context, data);
            drain();
            graph.EndFrame();
        }
        const float3 reread_radiance = LT::EvaluateCpuEnvironment(runtime_snapshot, probe_direction);
        check(std::abs(preserved_radiance.x - reread_radiance.x) < 1e-6f &&
                  std::abs(preserved_radiance.y - reread_radiance.y) < 1e-6f &&
                  std::abs(preserved_radiance.z - reread_radiance.z) < 1e-6f,
              "generated-environment-owned-cpu-copy-survives-return-to-shader-readable-resource-state");

        latlong_generation.reset();
        latlong.reset();
        drain();
        (void)app;
    }
}
