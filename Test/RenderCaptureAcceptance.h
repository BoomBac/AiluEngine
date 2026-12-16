#pragma once
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Geometry.h"

#include "Render/SphericalHarmonicsProjector.h"
#include "Render/Features/CommonPasses.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include "Render/Camera.h"
#include "Render/RenderPipeline.h"
#include "Render/Mesh.h"
#include "Render/Renderer.h"
#include "Render/Features/MiscPasses.h"
#include <cmath>
#include <fstream>
#include <limits>
#include "RHI/DX12/D3DCommandBuffer.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Scene.h"
#include <array>
#include <atomic>
#include <vector>

namespace
{
    constexpr std::array<std::array<f32, 3>, 6> kCaptureFaceColors{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {0, 1, 1}, {1, 0, 1}}};

    struct CaptureTextureReadback
    {
        Ref<Ailu::Render::RenderTexture> _texture;
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 6> _readbacks;
        std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 6> _footprints{};
        std::array<u64, 6> _sizes{};
    };

    struct CaptureJobObservation
    {
        Ref<Ailu::Render::RenderTexture> _cube;
        Ref<Ailu::Render::CubeMapGenPass> _filter;
        Ref<SphericalHarmonicsProjector> _projector;
        std::array<CaptureTextureReadback, 3> _textures;
        SphericalHarmonicsL2 _sh{};
        std::atomic<bool> _ready{false};
        bool _snapshot_matches = false;
        u32 _completion_count = 0u;
    };

    void AddCaptureRoom(Scene &scene)
    {
        const Vector3f normals[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        const Vector3f ups[] = {{0, 1, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};
        for (u32 face = 0u; face < 6u; ++face)
        {
            const auto normal = normals[face], up = ups[face], right = CrossProduct(up, normal);
            const auto center = normal * 2.0f;
            auto mesh = MakeRef<Ailu::Render::Mesh>(std::format("M4 capture room face {}", face));
            mesh->SetVertices(HeapVector<Vector3f, EMemoryTag::kResource>{center - right * 2.0f - up * 2.0f, center - right * 2.0f + up * 2.0f,
                                               center + right * 2.0f + up * 2.0f, center + right * 2.0f - up * 2.0f});
            mesh->SetNormals(HeapVector<Vector3f, EMemoryTag::kResource>(4u, -normal));
            mesh->SetTangents(HeapVector<Vector4f, EMemoryTag::kResource>(4u, Vector4f(right.x, right.y, right.z, 1.0f)));
            mesh->SetUVs(HeapVector<Vector2f, EMemoryTag::kResource>(4u, Vector2f(0.5f, 0.5f)));
            mesh->SetVerticesCount(4u);
            mesh->AddSubmesh(HeapVector<u32, EMemoryTag::kResource>{0u, 1u, 2u, 0u, 2u, 3u});
            mesh->SetBounds(Vector<AABB>(2u, AABB(Vector3f(-2.01f), Vector3f(2.01f))));
            mesh->Apply();
            auto material = Ailu::Render::Material::CreateStandard(std::format("M4 emissive room face {}", face));
            material->SetCullMode(ECullMode::kNone);
            material->SetVector("_AlbedoValue", Vector4f(0.0f, 0.0f, 0.0f, 1.0f));
            const auto &color = kCaptureFaceColors[face];
            material->SetVector("_EmissionValue", Vector4f(color[0], color[1], color[2], 1.0f));
            scene.AddObject(mesh, material);
        }
    }

    bool PrepareCaptureReadback(CaptureTextureReadback &readback, const Ref<Ailu::Render::RenderTexture> &texture, ID3D12Device *device)
    {
        readback._texture = texture;
        auto *native = texture->NativeResource().As<ID3D12Resource>();
        if (native == nullptr)
            return false;
        const auto desc = native->GetDesc();
        if (desc.Format != DXGI_FORMAT_R11G11B10_FLOAT || desc.DepthOrArraySize != 6u)
            return false;
        for (u32 face = 0u; face < 6u; ++face)
        {
            UINT rows = 0u;
            UINT64 row_size = 0u;
            device->GetCopyableFootprints(&desc, face * desc.MipLevels, 1u, 0u, &readback._footprints[face], &rows, &row_size, &readback._sizes[face]);
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC buffer{};
            buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = readback._sizes[face];
            buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1u;
            buffer.SampleDesc.Count = 1u;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                       IID_PPV_ARGS(&readback._readbacks[face]))))
                return false;
        }
        return true;
    }

    std::array<f32, 3> DecodeCapturePixel(u32 packed)
    {
        std::array<f32, 3> result{};
        for (u32 channel = 0u; channel < 3u; ++channel)
        {
            const u32 mantissa_bits = channel == 2u ? 5u : 6u;
            const u32 value = channel == 0u ? packed & 2047u : channel == 1u ? (packed >> 11u) & 2047u : packed >> 22u;
            const u32 exponent = value >> mantissa_bits, mantissa = value & ((1u << mantissa_bits) - 1u);
            result[channel] = exponent == 0u ? std::ldexp(static_cast<f32>(mantissa), -14 - static_cast<i32>(mantissa_bits))
                : exponent == 31u ? std::numeric_limits<f32>::infinity()
                : std::ldexp(1.0f + static_cast<f32>(mantissa) / static_cast<f32>(1u << mantissa_bits), static_cast<i32>(exponent) - 15);
        }
        return result;
    }

    bool CheckCapturePixels(const CaptureJobObservation &observation, std::ofstream &pixels, u32 job_index)
    {
        bool passed = true;
        for (u32 texture_index = 0u; texture_index < observation._textures.size(); ++texture_index)
            for (u32 face = 0u; face < 6u; ++face)
            {
                const auto &readback = observation._textures[texture_index];
                const D3D12_RANGE range{0u, static_cast<SIZE_T>(readback._sizes[face])}, no_write{0u, 0u};
                u8 *mapped = nullptr;
                if (FAILED(readback._readbacks[face]->Map(0u, &range, reinterpret_cast<void **>(&mapped))))
                    return false;
                const auto &footprint = readback._footprints[face];
                const u32 x = footprint.Footprint.Width / 2u, y = footprint.Footprint.Height / 2u;
                u32 packed = 0u;
                std::memcpy(&packed, mapped + footprint.Offset + y * footprint.Footprint.RowPitch + x * 4u, sizeof(packed));
                readback._readbacks[face]->Unmap(0u, &no_write);
                const auto decoded = DecodeCapturePixel(packed);
                f32 sum = 0.0f;
                for (u32 channel = 0u; channel < 3u; ++channel)
                {
                    passed &= std::isfinite(decoded[channel]);
                    // Specular mip 0 has roughness zero and must preserve the source face direction/color.
                    // Diffuse irradiance mixes neighboring faces; it has only the finite/nonblack smoke oracle here.
                    if (texture_index == 0u || texture_index == 2u)
                        passed &= std::abs(decoded[channel] - kCaptureFaceColors[face][channel]) < 0.02f;
                    sum += decoded[channel];
                }
                passed &= sum > 0.05f;
                pixels << job_index << ',' << texture_index << ',' << face << ',' << packed << ',' << decoded[0] << ',' << decoded[1]
                       << ',' << decoded[2] << '\n';
            }
        return passed;
    }

    bool CheckCaptureSH(const CaptureJobObservation &observation, std::ofstream &values, u32 job_index)
    {
        // Independent CPU quadrature over the known room radiance, including the production diffuse band convolution.
        std::array<std::array<double, 3>, 9> expected{};
        constexpr u32 kSize = 16u;
        constexpr double kPi = 3.14159265358979323846;
        for (u32 face = 0u; face < 6u; ++face)
            for (u32 y = 0u; y < kSize; ++y)
                for (u32 x = 0u; x < kSize; ++x)
                {
                    const double u = (x + 0.5) * 2.0 / kSize - 1.0, v = (y + 0.5) * 2.0 / kSize - 1.0;
                    const std::array<std::array<double, 3>, 6> directions{{{1, -v, -u}, {-1, -v, u}, {u, 1, v}, {u, -1, -v},
                                                                                       {u, -v, 1}, {-u, -v, -1}}};
                    const double length = std::sqrt(1.0 + u * u + v * v);
                    const double a = directions[face][0] / length, b = directions[face][1] / length, c = directions[face][2] / length;
                    const double weight = 4.0 / (kSize * kSize * length * length * length);
                    const double basis[] = {0.2820947918, 0.4886025119 * b, 0.4886025119 * c, 0.4886025119 * a,
                                            1.0925484306 * a * b, 1.0925484306 * b * c, 0.3153915653 * (3.0 * c * c - 1.0),
                                            1.0925484306 * a * c, 0.5462742153 * (a * a - b * b)};
                    for (u32 coefficient = 0u; coefficient < 9u; ++coefficient)
                        for (u32 channel = 0u; channel < 3u; ++channel)
                            expected[coefficient][channel] += kCaptureFaceColors[face][channel] * basis[coefficient] * weight;
                }
        bool passed = true;
        for (u32 coefficient = 0u; coefficient < 9u; ++coefficient)
            for (u32 channel = 0u; channel < 3u; ++channel)
            {
                const double scale = coefficient == 0u ? kPi : coefficient < 4u ? 2.0 * kPi / 3.0 : kPi / 4.0;
                const double reference = expected[coefficient][channel] * scale;
                const f32 actual = observation._sh._coefficients[coefficient][channel];
                passed &= std::isfinite(actual) && std::abs(actual - reference) < 0.02 + std::abs(reference) * 0.01;
                values << job_index << ',' << coefficient << ',' << channel << ',' << actual << ',' << reference << '\n';
            }
        return passed;
    }

    struct VolumePreviewObservation
    {
        Ref<Ailu::Render::RenderTexture> _color;
        Ref<Ailu::Render::RenderTexture> _depth;
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 2> _readbacks;
        std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 2> _footprints{};
        std::array<u64, 2> _sizes{};
        std::array<u32, 2> _pixel_strides{};
        std::atomic<bool> _copied{false};
        u32 _target_callbacks = 0u;
        u32 _callbacks_at_remove = 0u;
        bool _callback_main_thread = true;
        bool _graph_contract = false;
        bool _removed = false;
        bool _pass_released = false;
        bool _srgb = false;
    };

    class VolumePreviewReadbackPass final : public Ailu::Render::RenderPass
    {
    public:
        VolumePreviewReadbackPass(const Ref<VolumeTexturePreviewPass> &volume, const Ref<VolumePreviewObservation> &observation)
            : Ailu::Render::RenderPass("M4VolumePreviewReadback"), _volume(volume), _observation(observation) {}

        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &) override
        {
            const auto volume = _volume.lock();
            if (volume == nullptr || volume->_color_buffer == nullptr || volume->_depth_buffer == nullptr)
                return;
            const auto observation = _observation;
            if (observation->_color == nullptr)
            {
                observation->_color = volume->_color_buffer;
                observation->_depth = volume->_depth_buffer;
            }
            // Observe the previous execution of this same Pipeline-owned output Graph.
            for (const auto &snapshot : graph.GetDebugSnapshots())
            {
                const RDG::RenderGraphPassSnapshot *producer = nullptr, *readback = nullptr;
                bool color_output = false, depth_output = false;
                for (const auto &pass : snapshot._passes)
                {
                    if (pass._name == "VolumeTexturePreview")
                    {
                        producer = &pass;
                        for (const auto &access : pass._accesses)
                        {
                            color_output |= access._is_output && access._resource_name == observation->_color->Name() &&
                                access._access._usage == EResourceUsage::kWriteRTV;
                            depth_output |= access._is_output && access._resource_name == observation->_depth->Name() &&
                                access._access._usage == EResourceUsage::kDSV;
                        }
                    }
                    if (pass._name == "M4VolumePreviewReadback")
                        readback = &pass;
                }
                observation->_graph_contract |= snapshot._execution_status == "Executed" && color_output && depth_output &&
                    producer != nullptr && readback != nullptr && producer->_sorted_index < readback->_sorted_index &&
                    std::count_if(readback->_accesses.begin(), readback->_accesses.end(), [](const auto &access)
                    {
                        return !access._is_output && access._has_producer && access._access._usage == EResourceUsage::kCopySrc;
                    }) == 2u;
            }
            auto *device = static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get()).GetDevice();
            const Ref<Ailu::Render::RenderTexture> textures[] = {observation->_color, observation->_depth};
            for (u32 index = 0u; index < 2u; ++index)
            {
                if (observation->_readbacks[index] != nullptr)
                    continue;
                auto *resource = textures[index]->NativeResource().As<ID3D12Resource>();
                if (resource == nullptr)
                    return; // The first Graph execution creates its imported targets.
                const auto desc = resource->GetDesc();
                if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.DepthOrArraySize != 1u || desc.MipLevels != 1u)
                    return;
                UINT rows = 0u;
                UINT64 row_bytes = 0u;
                device->GetCopyableFootprints(&desc, 0u, 1u, 0u, &observation->_footprints[index], &rows, &row_bytes, &observation->_sizes[index]);
                observation->_pixel_strides[index] = static_cast<u32>(row_bytes / desc.Width);
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = D3D12_HEAP_TYPE_READBACK;
                D3D12_RESOURCE_DESC buffer{};
                buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                buffer.Width = observation->_sizes[index];
                buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1u;
                buffer.SampleDesc.Count = 1u;
                buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                           IID_PPV_ARGS(&observation->_readbacks[index]))))
                    return;
            }
            observation->_srgb = RHI::GetFormatInfo(observation->_color->GetPhysicalTextureDesc()._format)._is_srgb;
            const auto color = graph.Import(observation->_color.get()), depth = graph.Import(observation->_depth.get());
            graph.AddPass("M4VolumePreviewReadback", RDG::PassDesc{RDG::EPassType::kCopy}, [color, depth](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(color, EResourceUsage::kCopySrc);
                builder.Read(depth, EResourceUsage::kCopySrc);
            }, [observation](RDG::RenderGraph &, CommandBuffer *commands, const RenderPassContext &)
            {
                commands->RecordNativeCallback([observation](RHICommandBuffer *recording)
                {
                    auto *native_commands = static_cast<RHI::DX12::D3DCommandBuffer *>(recording)->NativeCmdList();
                    const Ref<Ailu::Render::RenderTexture> textures[] = {observation->_color, observation->_depth};
                    for (u32 index = 0u; index < 2u; ++index)
                    {
                        D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
                        source.pResource = textures[index]->NativeResource().As<ID3D12Resource>();
                        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                        source.SubresourceIndex = 0u; // Depth plane 0; the stencil plane is not part of this oracle.
                        destination.pResource = observation->_readbacks[index].Get();
                        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                        destination.PlacedFootprint = observation->_footprints[index];
                        native_commands->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
                    }
                    observation->_copied.store(true, std::memory_order_release);
                });
            });
        }

    private:
        Weak<VolumeTexturePreviewPass> _volume;
        Ref<VolumePreviewObservation> _observation;
    };

    bool CheckVolumePreviewPixels(const VolumePreviewObservation &observation, const std::filesystem::path &directory)
    {
        if (!observation._copied.load(std::memory_order_acquire) || observation._pixel_strides[0] != 4u || observation._pixel_strides[1] < 4u)
            return false;
        std::array<u8 *, 2> mapped{};
        for (u32 index = 0u; index < 2u; ++index)
        {
            const D3D12_RANGE range{0u, static_cast<SIZE_T>(observation._sizes[index])};
            if (FAILED(observation._readbacks[index]->Map(0u, &range, reinterpret_cast<void **>(&mapped[index]))))
            {
                const D3D12_RANGE no_write{0u, 0u};
                if (mapped[0] != nullptr)
                    observation._readbacks[0]->Unmap(0u, &no_write);
                return false;
            }
        }
        constexpr std::array<f32, 3> kLinearColor{0.125f, 0.5f, 0.875f};
        std::array<i32, 3> expected{};
        for (u32 channel = 0u; channel < 3u; ++channel)
        {
            const f32 value = kLinearColor[channel];
            const f32 encoded = observation._srgb ? 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f : value;
            expected[channel] = static_cast<i32>(std::round(encoded * 255.0f));
        }
        std::ofstream pixels(directory / "volume-preview-pixels.csv");
        pixels << "x,y,r,g,b,a,depth,color_matches,depth_written\n";
        u32 color_matches = 0u, depth_written = 0u;
        for (u32 y = 28u; y < 36u; ++y)
            for (u32 x = 28u; x < 36u; ++x)
            {
                const auto &color_layout = observation._footprints[0], &depth_layout = observation._footprints[1];
                const u8 *pixel = mapped[0] + color_layout.Offset + y * color_layout.Footprint.RowPitch + x * 4u;
                f32 depth = 0.0f;
                std::memcpy(&depth, mapped[1] + depth_layout.Offset + y * depth_layout.Footprint.RowPitch +
                                      x * observation._pixel_strides[1], sizeof(depth));
                bool color_match = pixel[3] == 255u;
                for (u32 channel = 0u; channel < 3u; ++channel)
                    color_match &= std::abs(static_cast<i32>(pixel[channel]) - expected[channel]) <= 2;
                const bool valid_depth = std::isfinite(depth) && depth > 1.0e-6f && depth < 1.0f - 1.0e-6f;
                color_matches += color_match;
                depth_written += valid_depth;
                pixels << x << ',' << y << ',' << static_cast<u32>(pixel[0]) << ',' << static_cast<u32>(pixel[1]) << ','
                       << static_cast<u32>(pixel[2]) << ',' << static_cast<u32>(pixel[3]) << ',' << depth << ',' << color_match << ',' << valid_depth << '\n';
            }
        const D3D12_RANGE no_write{0u, 0u};
        for (u32 index = 0u; index < 2u; ++index)
            observation._readbacks[index]->Unmap(0u, &no_write);
        std::cout << "M4 VolumePreview color_samples=" << color_matches << "/64 depth_written=" << depth_written << "/64 srgb=" << observation._srgb << '\n';
        return color_matches >= 16u && depth_written >= 16u;
    }

    bool VerifyCaptureJobs(AcceptanceApplication &app, RenderPipeline &pipeline, Scene &scene, Ailu::Render::Camera &main_camera,
                           const std::filesystem::path &directory)
    {
        const bool previous_async = g_engine_config._enable_async_pso_compilation;
        g_engine_config._enable_async_pso_compilation = false;
        pipeline.GetRenderer()->SetRenderGraphDebugEnabled(true);
        for (auto *feature : pipeline.GetRenderer()->GetFeatures())
            feature->SetActive(false);
        main_camera.Position(Vector3f::kZero);
        main_camera._anti_aliasing = EAntiAliasing::kNone;
        main_camera._postprocess_enabled = false;
        main_camera._is_render_sky_box = false;
        // The room is emissive. The independent procedural sky bake must not compete with the tested cubemap filter under GBV.
        const auto environment_entity = scene.AddObject("Capture Test Environment");
        auto &environment = scene.GetRegister().AddComponent<ECS::EnvironmentComponent>(environment_entity);
        environment._source = ECS::EEnvironmentSource::kTexture;
        environment._render_sky = false;
        environment._enable_ibl = false;
        AddCaptureRoom(scene);
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<RHI::DX12::D3DContext &>(context).GetDevice();
        std::array<Ref<CaptureJobObservation>, 2> observations;
        bool passed = true;
        for (u32 index = 0u; index < observations.size(); ++index)
        {
            auto &observation = observations[index];
            observation = MakeRef<CaptureJobObservation>();
            observation->_cube = Ailu::Render::RenderTexture::Create(16u, std::format("M4Capture{}", index), ERenderTargetFormat::kDefaultHDR, false, false, false);
            context.CreateResourceSync(observation->_cube.get());
            observation->_filter = MakeRef<Ailu::Render::CubeMapGenPass>(observation->_cube.get(), 16u);
            observation->_projector = MakeRef<SphericalHarmonicsProjector>();
            context.CreateResourceSync(observation->_filter->_radiance_map.get());
            context.CreateResourceSync(observation->_filter->_prefilter_cubemap.get());
            passed &= PrepareCaptureReadback(observation->_textures[0], observation->_cube, device);
            passed &= PrepareCaptureReadback(observation->_textures[1], observation->_filter->_radiance_map, device);
            passed &= PrepareCaptureReadback(observation->_textures[2], observation->_filter->_prefilter_cubemap, device);
        }
        if (!passed)
        {
            g_engine_config._enable_async_pso_compilation = previous_async;
            return false;
        }
        TextureDesc volume_desc;
        volume_desc._width = volume_desc._height = volume_desc._depth = 4u;
        volume_desc._mip_num = 1u;
        volume_desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        volume_desc._dimension = ETextureDimension::kTex3D;
        volume_desc._is_linear = true;
        volume_desc._is_color_target = false;
        auto volume_source = Texture3D::Create(volume_desc);
        volume_source->Name("M4VolumeConstantColor");
        std::vector<std::array<f32, 4>> volume_pixels(64u, {0.125f, 0.5f, 0.875f, 1.0f});
        volume_source->SetPixelData(reinterpret_cast<u8 *>(volume_pixels.data()), 0u);
        volume_source->ApplySync();
        auto volume = MakeRef<VolumeTexturePreviewPass>();
        const Weak<VolumeTexturePreviewPass> volume_weak = volume;
        const auto volume_observation = MakeRef<VolumePreviewObservation>();
        volume->_source_texture = volume_source;
        volume->_view_size = {64, 64};
        volume->_slice_mat->SetVector("_Color", Vector4f::kOne);
        volume->_slice_mat->SetFloat("_Mipmap", 0.0f);
        volume->_on_target_ready = [volume_observation](Ailu::Render::RenderTexture *target)
        {
            ++volume_observation->_target_callbacks;
            volume_observation->_callback_main_thread &= Application::IsMainThread() && target != nullptr &&
                target->Width() == 64u && target->Height() == 64u;
        };
        auto volume_readback = MakeRef<VolumePreviewReadbackPass>(volume, volume_observation);
        passed &= pipeline.AddOutputPass(volume) && !pipeline.AddOutputPass(volume) && pipeline.AddOutputPass(volume_readback);
        u32 frame = 0u, rejected_completions = 0u;
        bool submitted = false;
        Vector<RDG::RenderGraphDebugSnapshot> capture_snapshots;
        const auto completion_for = [&](const Ref<CaptureJobObservation> &observation)
        {
            return [observation](RDG::RenderGraph &graph, RDG::RGHandle cube, RenderPassContext &data)
            {
                ++observation->_completion_count;
                observation->_snapshot_matches = data._view._is_cubemap && data._view._camera != nullptr &&
                    data._view._camera->Position().x == 0.0f && data._view._camera->Position().y == 0.0f &&
                    data._view._camera->Position().z == 0.0f && data._view._request._feature_flags == 0u;
                observation->_filter->OnRecordRenderGraph(graph, data);
                const auto sh = observation->_projector->RecordRenderGraph(graph, cube);
                std::array<RDG::RGHandle, 3> textures{cube, graph.Import(observation->_filter->_radiance_map.get()),
                                                    graph.Import(observation->_filter->_prefilter_cubemap.get())};
                graph.AddPass("M4CaptureReadback", RDG::PassDesc{RDG::EPassType::kCopy}, [textures, sh](RDG::RenderGraphBuilder &builder)
                {
                    for (auto texture : textures)
                        builder.ReadRange(texture, EResourceUsage::kCopySrc, 0u, 1u, 0u, 6u);
                    builder.Read(sh, EResourceUsage::kCopySrc);
                }, [observation, sh](RDG::RenderGraph &pass_graph, CommandBuffer *commands, const RenderPassContext &)
                {
                    commands->RecordNativeCallback([observation](RHICommandBuffer *recording)
                    {
                        auto *native_commands = static_cast<RHI::DX12::D3DCommandBuffer *>(recording)->NativeCmdList();
                        for (const auto &readback : observation->_textures)
                        {
                            auto *resource = readback._texture->NativeResource().As<ID3D12Resource>();
                            const auto desc = resource->GetDesc();
                            for (u32 face = 0u; face < 6u; ++face)
                            {
                                D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
                                source.pResource = resource;
                                source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                                source.SubresourceIndex = face * desc.MipLevels;
                                destination.pResource = readback._readbacks[face].Get();
                                destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                                destination.PlacedFootprint = readback._footprints[face];
                                native_commands->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
                            }
                        }
                    });
                    commands->ReadbackBuffer(pass_graph.Resolve<GPUBuffer>(sh), false, sizeof(SphericalHarmonicsL2),
                                             [observation](const u8 *bytes, u32 size)
                    {
                        if (bytes != nullptr && size >= sizeof(SphericalHarmonicsL2))
                        {
                            std::memcpy(&observation->_sh, bytes, sizeof(SphericalHarmonicsL2));
                            observation->_ready.store(true, std::memory_order_release);
                        }
                    });
                });
            };
        };
        app._prepare_render = [&]()
        {
            ++frame;
            if (frame == 34u)
            {
                volume_observation->_callbacks_at_remove = volume_observation->_target_callbacks;
                volume_observation->_removed = pipeline.RemoveOutputPass(volume.get());
                volume.reset();
                volume_source.reset();
                volume_observation->_pass_released = volume_weak.expired();
            }
            if (frame != 30u)
                return;
            Ailu::Render::Camera temporary(1.0f, 0.1f, 10.0f);
            temporary.Position(Vector3f::kZero);
            temporary._anti_aliasing = EAntiAliasing::kNone;
            temporary._postprocess_enabled = false;
            temporary._is_render_sky_box = false;
            auto request = MakeReflectionProbeRenderRequest(1.0f);
            request._enable_shadows = false;
            request._feature_flags = 0u;
            temporary.TargetTexture(observations[0]->_cube.get());
            const auto rejected = [&](RDG::RenderGraph &, RDG::RGHandle, RenderPassContext &) { ++rejected_completions; };
            passed &= pipeline.SubmitCapture(scene, temporary, request, rejected, [] { return false; }) != 0u;
            auto other_scene = MakeRef<Scene>("M4 rejected stale Scene");
            passed &= pipeline.SubmitCapture(*other_scene, temporary, request, rejected) != 0u;
            passed &= pipeline.SubmitCapture(scene, temporary, request, completion_for(observations[0])) != 0u;
            temporary.TargetTexture(observations[1]->_cube.get());
            request._purpose = ERenderPurpose::kStaticDiffuseProbe;
            passed &= pipeline.SubmitCapture(scene, temporary, request, completion_for(observations[1])) != 0u;
            // The two valid requests must render the prior state even after this local camera is mutated and destroyed.
            temporary.Position({50.0f, 30.0f, 20.0f});
            temporary._layer_mask = 0u;
            temporary.TargetTexture(nullptr);
            submitted = true;
        };
        app._after_render = [&]()
        {
            if (!submitted)
                return;
            if (frame == 30u)
                capture_snapshots = pipeline.GetRenderer()->GetRenderGraphDebugSnapshots();
            context.WaitForGpu();
            const bool captures_ready = observations[0]->_ready.load(std::memory_order_acquire) && observations[1]->_ready.load(std::memory_order_acquire);
            if ((frame >= 36u && captures_ready) || frame > 180u)
                app.Stop();
        };
        app.Run();
        app._prepare_render = app._after_render = {};
        context.WaitForGpu();
        if (volume != nullptr)
        {
            pipeline.RemoveOutputPass(volume.get());
            volume.reset();
        }
        passed &= pipeline.RemoveOutputPass(volume_readback.get());
        volume_readback.reset();
        const bool volume_pixels_match = CheckVolumePreviewPixels(*volume_observation, directory);
        const bool volume_passed = volume_observation->_removed && volume_observation->_pass_released && volume_observation->_callback_main_thread &&
            volume_observation->_callbacks_at_remove >= 2u && volume_observation->_target_callbacks == volume_observation->_callbacks_at_remove &&
            volume_observation->_graph_contract && volume_pixels_match;
        passed &= volume_passed;
        std::cout << "M4 VolumePreview result=" << volume_passed << " graph=" << volume_observation->_graph_contract
                  << " callbacks=" << volume_observation->_target_callbacks << " removed=" << volume_observation->_removed
                  << " pass_released=" << volume_observation->_pass_released << '\n';
        std::ofstream(directory / "volume-preview.json") << "{\"result\":\"" << (volume_passed ? "PASS" : "FAIL")
            << "\",\"graph_contract\":" << volume_observation->_graph_contract << ",\"target_callbacks\":" << volume_observation->_target_callbacks
            << ",\"callbacks_at_remove\":" << volume_observation->_callbacks_at_remove << ",\"main_thread\":" << volume_observation->_callback_main_thread
            << ",\"pass_released\":" << volume_observation->_pass_released << ",\"color_depth_pixels\":" << volume_pixels_match
            << ",\"srgb\":" << volume_observation->_srgb << ",\"editor_visual_acceptance\":false}\n";
        passed &= submitted && frame <= 180u && rejected_completions == 0u;
        bool graph_contract = true;
        std::ofstream graph_checks(directory / "capture-graph.csv");
        graph_checks << "job,view_id,final_blit,array_slice,radiance_index,prefilter_index,sh_index,readback_index,result\n";
        for (u32 index = 0u; index < observations.size(); ++index)
        {
            const String target_name = observations[index]->_cube->Name();
            std::array<bool, 6> written_faces{};
            u32 face_count = 0u, tail_count = 0u;
            for (const auto &snapshot : capture_snapshots)
            {
                const RDG::RenderGraphPassSnapshot *final_blit = nullptr;
                u32 face = ~0u, radiance = ~0u, prefilter = ~0u, sh = ~0u, readback = ~0u;
                bool producer_contract = true;
                for (const auto &pass : snapshot._passes)
                {
                    if (pass._name.starts_with("CubemapFinalBlit_"))
                        for (const auto &access : pass._accesses)
                            if (access._is_output && access._resource_name == target_name)
                            {
                                final_blit = &pass;
                                face = access._access._array_slice;
                                graph_contract &= !access._access._all_sub_resources && access._access._mip_level == 0u &&
                                    access._access._mip_count == 1u && access._access._array_slice_count == 1u;
                            }
                    if (pass._name == "RadianceGen") radiance = pass._sorted_index;
                    if (pass._name == "EnvmapGen") prefilter = pass._sorted_index;
                    if (pass._name == "SphericalHarmonicsProject") sh = pass._sorted_index;
                    if (pass._name == "M4CaptureReadback")
                    {
                        readback = pass._sorted_index;
                        producer_contract &= std::count_if(pass._accesses.begin(), pass._accesses.end(), [](const auto &access)
                        {
                            return !access._is_output && access._has_producer;
                        }) == 4u;
                    }
                    if (pass._name == "RadianceGen" || pass._name == "EnvmapGen" || pass._name == "SphericalHarmonicsProject")
                        producer_contract &= std::any_of(pass._accesses.begin(), pass._accesses.end(), [&](const auto &access)
                        {
                            return !access._is_output && access._resource_name == target_name && access._has_producer;
                        });
                }
                if (final_blit == nullptr)
                    continue;
                graph_contract &= producer_contract;
                ++face_count;
                const bool valid_face = face < 6u && !written_faces[std::min(face, 5u)];
                graph_contract &= valid_face && snapshot._execution_status == "Executed";
                if (face < 6u)
                    written_faces[face] = true;
                const bool has_tail = readback != ~0u;
                if (has_tail)
                {
                    ++tail_count;
                    graph_contract &= face == 5u && radiance != ~0u && prefilter != ~0u && sh != ~0u &&
                        final_blit->_sorted_index < radiance && final_blit->_sorted_index < prefilter && final_blit->_sorted_index < sh &&
                        radiance < readback && prefilter < readback && sh < readback;
                }
                graph_checks << index << ',' << snapshot._view_id << ',' << final_blit->_sorted_index << ',' << face << ','
                             << radiance << ',' << prefilter << ',' << sh << ',' << readback << ',' << graph_contract << '\n';
            }
            graph_contract &= face_count == 6u && tail_count == 1u &&
                std::all_of(written_faces.begin(), written_faces.end(), [](bool value) { return value; });
        }
        passed &= graph_contract;
        std::cout << "M4 capture Graph subresources/order=" << graph_contract << " snapshots=" << capture_snapshots.size() << '\n';
        std::ofstream pixels(directory / "capture-pixels.csv"), sh_values(directory / "capture-sh.csv");
        pixels << "job,texture,face,packed,r,g,b\n";
        sh_values << "job,coefficient,channel,actual,reference\n";
        for (u32 index = 0u; index < observations.size(); ++index)
        {
            const auto &observation = *observations[index];
            const bool ready = observation._ready.load(std::memory_order_acquire);
            const bool job_passed = ready && observation._completion_count == 1u && observation._snapshot_matches &&
                CheckCapturePixels(observation, pixels, index) && CheckCaptureSH(observation, sh_values, index);
            passed &= job_passed;
            std::cout << "M4 capture job=" << index << " completion=" << observation._completion_count << " ready=" << ready
                      << " snapshot=" << observation._snapshot_matches << " pixels/sh=" << job_passed << '\n';
        }
        std::ofstream(directory / "capture-jobs.json") << "{\"result\":\"" << (passed ? "PASS" : "FAIL")
            << "\",\"frames\":" << frame << ",\"valid_jobs\":2,\"rejected_completions\":" << rejected_completions
            << ",\"scene_geometry\":true,\"pixel_samples\":36,\"sh_components\":54,\"prefilter_mip0_palette\":true"
            << ",\"diffuse_irradiance_numeric_oracle\":false,\"volume_preview_smoke\":" << volume_passed << ",\"editor_visual_acceptance\":false}\n";
        g_engine_config._enable_async_pso_compilation = previous_async;
        return passed;
    }
}
