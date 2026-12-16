#include "Framework/Common/Log.h"
#include <thread>
#include <chrono>
#include <fstream>
#include <cstring>
#include "Render/GpuResourceRegistry.h"
#pragma once

#include "FrameResourceValidation.h"
#include "CapturedTextureNativeValidation.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Camera.h"
#include "Render/Material.h"
#include "Render/RenderDefaults.h"
#include "Render/Shader.h"
#include "RHI/Device.h"
#include "../Engine/Src/Render/RenderGraph/RenderGraphTextureDebugger.h"
#include <limits>

namespace Ailu::Tests
{
    namespace GraphicsAnalyzerFormatDetail
    {
        using namespace Render;
        using namespace Render::FrameDebugger;
        constexpr u32 kExtent = 8u;

        struct FormatCase
        {
            const char *_name;
            EALGFormat _legacy;
            RHI::EPixelFormat _logical;
            DXGI_FORMAT _native;
        };

        constexpr std::array<FormatCase, 6> kFormats{{
            {"R11G11B10Float", EALGFormat::kALGFormatR11G11B10_FLOAT, RHI::EPixelFormat::kR11G11B10Float, DXGI_FORMAT_R11G11B10_FLOAT},
            {"R32Float", EALGFormat::kALGFormatR32_FLOAT, RHI::EPixelFormat::kR32Float, DXGI_FORMAT_R32_FLOAT},
            {"RGBA16Unorm", EALGFormat::kALGFormatR16G16B16A16_UNORM, RHI::EPixelFormat::kRGBA16Unorm, DXGI_FORMAT_R16G16B16A16_UNORM},
            {"BGRA8Unorm", EALGFormat::kALGFormatB8G8R8A8_UNORM, RHI::EPixelFormat::kBGRA8Unorm, DXGI_FORMAT_B8G8R8A8_UNORM},
            {"RGB10A2Unorm", EALGFormat::kALGFormatR10G10B10A2_UNORM, RHI::EPixelFormat::kRGB10A2Unorm, DXGI_FORMAT_R10G10B10A2_UNORM},
            {"RGBA8UnormSrgb", EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB, RHI::EPixelFormat::kRGBA8UnormSrgb, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB}
        }};

        inline std::array<u8, 4> SrgbCodepoints(u32 phase, u32 quadrant)
        {
            constexpr std::array<std::array<u8, 4>, 8> kCodes{{
                {128u, 64u, 192u, 128u}, {0u, 128u, 32u, 128u}, {192u, 255u, 128u, 128u}, {32u, 192u, 64u, 128u},
                {192u, 128u, 64u, 64u}, {128u, 192u, 255u, 64u}, {64u, 0u, 192u, 64u}, {32u, 64u, 128u, 64u}
            }};
            return kCodes[phase * 4u + quadrant];
        }

        inline f32 SrgbLinear(u8 code)
        {
            // Precomputed ((code / 255 + .055) / 1.055)^2.4, independent of the production CPU decoder and GPU shader.
            switch (code)
            {
            case 0u: return 0.0f;
            case 32u: return 0.014443843596092545f;
            case 64u: return 0.05126945837404324f;
            case 128u: return 0.21586050011389926f;
            case 192u: return 0.5271151257058131f;
            case 255u: return 1.0f;
            default: throw std::runtime_error("Unknown sRGB fixture codepoint");
            }
        }

        struct SrgbMeasurement { f64 _roundtrip_code, _code_ulp; bool _accepted; };
        struct SrgbStatistics { u32 _live_rgb_channels = 0u, _exact_endpoint_channels = 0u, _negative_controls = 0u; f64 _max_code_ulp = 0.0; };

        inline SrgbMeasurement MeasureSrgb(u8 code, f32 actual)
        {
            // D3D spec 3.2.3.7: measure error on the sRGB code side after ideal inverse transfer, without integer rounding.
            // https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm#3.2.3.7%20SRGB%20-%3E%20FLOAT
            if (!std::isfinite(actual) || actual < 0.0f || actual > 1.0f)
                return {std::numeric_limits<f64>::quiet_NaN(), std::numeric_limits<f64>::infinity(), false};
            const f64 linear = actual;
            const f64 encoded = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
            const f64 roundtrip_code = encoded * 255.0;
            const f64 code_ulp = std::abs(roundtrip_code - code);
            const bool endpoint = code == 0u || code == 255u;
            const bool accepted = endpoint ? actual == (code == 0u ? 0.0f : 1.0f) :
                code_ulp <= static_cast<f64>(D3D12_SRGB_TO_FLOAT_TOLERANCE_IN_ULP);
            return {roundtrip_code, code_ulp, accepted};
        }

        inline u32 CheckSrgbControls(std::ofstream &controls)
        {
            controls << "control,code,actual,roundtrip_code,code_ulp,expected_accept,actual_accept\n";
            for (u8 code : {0u, 32u, 64u, 128u, 192u, 255u})
            {
                const auto actual = SrgbLinear(code);
                const auto measurement = MeasureSrgb(code, actual);
                controls << "ideal-positive," << static_cast<u32>(code) << std::format(",{:.9g},{:.12g},{:.12g},1,{}\n", actual,
                    measurement._roundtrip_code, measurement._code_ulp, measurement._accepted);
                RequirePool(measurement._accepted, "sRGB code-ULP oracle rejected a known ideal positive control");
            }
            const f64 once = SrgbLinear(128u);
            const auto twice = static_cast<f32>(std::pow((once + 0.055) / 1.055, 2.4));
            struct Control { const char *_name; u8 _code; f32 _actual; };
            const std::array<Control, 5> negatives{{
                {"double-decode", 128u, twice}, {"encoded-without-decode", 128u, 128.0f / 255.0f}, {"zero-instead-of-128", 128u, 0.0f},
                {"wrong-zero-endpoint", 0u, std::nextafter(0.0f, 1.0f)}, {"wrong-one-endpoint", 255u, std::nextafter(1.0f, 0.0f)}
            }};
            for (const auto &control : negatives)
            {
                const auto measurement = MeasureSrgb(control._code, control._actual);
                controls << control._name << ',' << static_cast<u32>(control._code) << std::format(",{:.9g},{:.12g},{:.12g},0,{}\n", control._actual,
                    measurement._roundtrip_code, measurement._code_ulp, measurement._accepted);
                controls.flush();
                RequirePool(!measurement._accepted, "sRGB code-ULP oracle accepted a broken decode or inexact endpoint negative control");
            }
            return static_cast<u32>(negatives.size());
        }

        // Independent codepoint definitions, not a call into production format decoding. Every clear input is representable in its source format.
        inline std::array<f32, 4> Expected(const FormatCase &format, u32 phase, u32 quadrant)
        {
            switch (format._logical)
            {
            case RHI::EPixelFormat::kR11G11B10Float:
                return phase == 0u ? std::array<f32, 4>{0.25f + 0.125f * quadrant, 0.5f, 2.0f, 1.0f} :
                    std::array<f32, 4>{1.0f + 0.125f * quadrant, 1.5f, 0.25f, 1.0f};
            case RHI::EPixelFormat::kR32Float:
            {
                const f32 red = (phase == 0u ? -0.5f : 0.75f) + 0.25f * quadrant;
                return {red, red, red, 1.0f};
            }
            case RHI::EPixelFormat::kRGBA16Unorm:
                return phase == 0u ? std::array<f32, 4>{(8192.0f + 4096.0f * quadrant) / 65535.0f, 16384.0f / 65535.0f,
                    49152.0f / 65535.0f, 1.0f} : std::array<f32, 4>{(32768.0f + 4096.0f * quadrant) / 65535.0f,
                    49152.0f / 65535.0f, 16384.0f / 65535.0f, 32768.0f / 65535.0f};
            case RHI::EPixelFormat::kBGRA8Unorm:
                return phase == 0u ? std::array<f32, 4>{(32.0f + 16.0f * quadrant) / 255.0f, 64.0f / 255.0f, 192.0f / 255.0f, 1.0f} :
                    std::array<f32, 4>{(160.0f + 16.0f * quadrant) / 255.0f, 192.0f / 255.0f, 32.0f / 255.0f, 128.0f / 255.0f};
            case RHI::EPixelFormat::kRGB10A2Unorm:
                return phase == 0u ? std::array<f32, 4>{(128.0f + 64.0f * quadrant) / 1023.0f, 256.0f / 1023.0f, 768.0f / 1023.0f, 1.0f} :
                    std::array<f32, 4>{(512.0f + 64.0f * quadrant) / 1023.0f, 768.0f / 1023.0f, 128.0f / 1023.0f, 1.0f / 3.0f};
            case RHI::EPixelFormat::kRGBA8UnormSrgb:
            {
                const auto code = SrgbCodepoints(phase, quadrant);
                return {SrgbLinear(code[0]), SrgbLinear(code[1]), SrgbLinear(code[2]), code[3] / 255.0f};
            }
            default: throw std::runtime_error("Format fixture has no independent expected codepoint definition");
            }
        }

        inline void Fill(CommandBuffer &command, RenderTexture &texture, FormatCase format, u32 phase)
        {
            command.RecordNativeCallback([handle = texture.Handle(), format, phase](RHICommandBuffer *rhi)
            {
                auto *source = dynamic_cast<Texture *>(GpuResourceRegistry::Get().Resolve(handle));
                RequirePool(source != nullptr, "Format fixture lost its retained source texture");
                auto *native = source->NativeResource().As<ID3D12Resource>();
                RequirePool(native != nullptr && native->GetDesc().Format == format._native, "Format fixture source native format mismatch");
                auto *command = static_cast<RHI::DX12::D3DCommandBuffer *>(rhi);
                Microsoft::WRL::ComPtr<ID3D12Device> device;
                RequirePool(SUCCEEDED(command->NativeCmdList()->GetDevice(IID_PPV_ARGS(&device))), "Format fixture has no native device");
                if (format._logical == RHI::EPixelFormat::kRGBA8UnormSrgb)
                {
                    // Copy encoded bytes directly: an sRGB RTV clear would introduce a second, hardware-defined encoding step.
                    const auto source_desc = native->GetDesc();
                    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
                    UINT rows = 0u;
                    UINT64 row_bytes = 0u, allocation_bytes = 0u;
                    device->GetCopyableFootprints(&source_desc, 0u, 1u, 0u, &footprint, &rows, &row_bytes, &allocation_bytes);
                    RequirePool(rows == kExtent && row_bytes == kExtent * 4u && allocation_bytes > 0u,
                        "sRGB format fixture footprint is invalid");
                    D3D12_RESOURCE_DESC upload_desc{};
                    upload_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                    upload_desc.Width = allocation_bytes;
                    upload_desc.Height = upload_desc.DepthOrArraySize = upload_desc.MipLevels = 1u;
                    upload_desc.SampleDesc.Count = 1u;
                    upload_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                    D3D12_HEAP_PROPERTIES upload_heap{};
                    upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
                    Microsoft::WRL::ComPtr<ID3D12Resource> upload;
                    RequirePool(SUCCEEDED(device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &upload_desc,
                        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload))), "sRGB raw-byte upload allocation failed");
                    u8 *mapped = nullptr;
                    const D3D12_RANGE no_read{0u, 0u};
                    RequirePool(SUCCEEDED(upload->Map(0u, &no_read, reinterpret_cast<void **>(&mapped))), "sRGB raw-byte upload map failed");
                    std::memset(mapped, 0, static_cast<size_t>(allocation_bytes));
                    for (u32 y = 0u; y < kExtent; ++y)
                        for (u32 x = 0u; x < kExtent; ++x)
                        {
                            const auto quadrant = (x >= kExtent / 2u ? 1u : 0u) + (y >= kExtent / 2u ? 2u : 0u);
                            const auto code = SrgbCodepoints(phase, quadrant);
                            std::memcpy(mapped + footprint.Offset + static_cast<size_t>(y) * footprint.Footprint.RowPitch + x * 4u,
                                code.data(), code.size());
                        }
                    upload->Unmap(0u, nullptr);
                    D3D12_TEXTURE_COPY_LOCATION from{};
                    from.pResource = upload.Get();
                    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    from.PlacedFootprint = footprint;
                    D3D12_TEXTURE_COPY_LOCATION to{};
                    to.pResource = native;
                    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    command->RetainResource(upload.Get());
                    command->RetainResource(native);
                    source->RequireState(rhi, EResourceState::kCopyDest, 0u);
                    command->NativeCmdList()->CopyTextureRegion(&to, 0u, 0u, 0u, &from, nullptr);
                    source->RequireState(rhi, EResourceState::kRenderTarget, 0u);
                    return;
                }
                D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
                heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
                heap_desc.NumDescriptors = 1u;
                Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
                RequirePool(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap))), "Format fixture RTV heap creation failed");
                D3D12_RENDER_TARGET_VIEW_DESC view{};
                view.Format = format._native;
                view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
                const auto rtv = heap->GetCPUDescriptorHandleForHeapStart();
                device->CreateRenderTargetView(native, &view, rtv);
                command->RetainPipelineObject(heap.Get());
                command->RetainResource(native);
                source->RequireState(rhi, EResourceState::kRenderTarget, 0u);
                for (u32 quadrant = 0u; quadrant < 4u; ++quadrant)
                {
                    const auto color = Expected(format, phase, quadrant);
                    const LONG left = static_cast<LONG>((quadrant & 1u) * (kExtent / 2u));
                    const LONG top = static_cast<LONG>((quadrant >> 1u) * (kExtent / 2u));
                    const D3D12_RECT rect{left, top, left + static_cast<LONG>(kExtent / 2u), top + static_cast<LONG>(kExtent / 2u)};
                    command->NativeCmdList()->ClearRenderTargetView(rtv, color.data(), 1u, &rect);
                }
            });
        }

        inline u64 Check(const CapturedTexturePixels &pixels, const FormatCase &format, u32 phase, const char *path, std::ofstream &observations,
            std::ofstream &srgb_observations, SrgbStatistics &srgb_stats)
        {
            RequirePool(pixels._width == kExtent && pixels._height == kExtent && pixels._rgba.size() == kExtent * kExtent * 4u,
                "Format preview changed expected source/output dimensions");
            for (u32 y = 0u; y < kExtent; ++y)
                for (u32 x = 0u; x < kExtent; ++x)
                {
                    const auto quadrant = (x >= kExtent / 2u ? 1u : 0u) + (y >= kExtent / 2u ? 2u : 0u);
                    const auto expected = Expected(format, phase, quadrant);
                    for (u32 channel = 0u; channel < 4u; ++channel)
                    {
                        const f32 actual = pixels._rgba[(static_cast<size_t>(y) * kExtent + x) * 4u + channel];
                        observations << format._name << ',' << path << ',' << phase << ',' << x << ',' << y << ',' << channel <<
                            std::format(",{:.9g},{:.9g}\n", expected[channel], actual);
                        const bool hardware_srgb = format._logical == RHI::EPixelFormat::kRGBA8UnormSrgb &&
                            std::strcmp(path, "LiveShader") == 0 && channel < 3u;
                        bool accepted = std::isfinite(actual) && std::abs(actual - expected[channel]) <= 0.000001f;
                        f64 code_ulp = 0.0;
                        if (hardware_srgb)
                        {
                            const auto code = SrgbCodepoints(phase, quadrant)[channel];
                            const auto measurement = MeasureSrgb(code, actual);
                            accepted = measurement._accepted;
                            code_ulp = measurement._code_ulp;
                            ++srgb_stats._live_rgb_channels;
                            const bool endpoint = code == 0u || code == 255u;
                            if (endpoint) ++srgb_stats._exact_endpoint_channels;
                            srgb_stats._max_code_ulp = std::max(srgb_stats._max_code_ulp, code_ulp);
                            srgb_observations << phase << ',' << x << ',' << y << ',' << channel << ',' << static_cast<u32>(code) <<
                                std::format(",{:.9g},{:.9g},{:.12g},{:.12g},{},{},{}\n", expected[channel], actual, measurement._roundtrip_code,
                                    code_ulp, D3D12_SRGB_TO_FLOAT_TOLERANCE_IN_ULP, endpoint, accepted);
                        }
                        if (!accepted)
                        {
                            observations.flush();
                            srgb_observations.flush();
                            throw std::runtime_error(std::format("Format preview oracle failure: format={} path={} phase={} x={} y={} channel={} "
                                "expected={:.9g} actual={:.9g} delta={:.9g} policy={} code_ulp={:.9g}", format._name, path, phase, x, y, channel,
                                expected[channel], actual, actual - expected[channel], hardware_srgb ? "D3D12-sRGB-code-ULP" : "abs1e-6", code_ulp));
                        }
                    }
                }
            observations.flush();
            srgb_observations.flush();
            return kExtent * kExtent;
        }

        inline Ref<const ImageCaptureCpuImage> ReadPreview(RenderTexture &texture)
        {
            struct ReadbackResult { std::mutex _mutex; Ref<const ImageCaptureCpuImage> _image; };
            const auto result = MakeRef<ReadbackResult>();
            ImageCaptureSequenceDesc sequence;
            sequence._write_manifest = false;
            sequence._memory_sink = [result](Ref<const ImageCaptureCpuImage> image, u64)
            { std::lock_guard lock(result->_mutex); result->_image = std::move(image); };
            const auto session = ImageCaptureService::BeginSequence(sequence);
            RequirePool(session != 0u, "Live format output could not start a readback session");
            struct Release
            {
                ImageCaptureSessionId _session;
                ~Release() { ImageCaptureService::Cancel(_session); ImageCaptureService::ReleaseMemorySession(_session); }
            } release{session};
            ImageCaptureTextureDesc range;
            range._all_sub_resources = false;
            range._has_explicit_restore_state = true;
            range._restore_state = EResourceState::kAllShaderResource;
            auto command = CommandBufferPool::Get("Read actual live format debugger output");
            RequirePool(ImageCaptureService::TryCapture(session, *command, &texture, range), "Live format output readback was rejected");
            GraphicsContext::Get().ExecuteCommandBuffer(command);
            CommandBufferPool::Release(command);
            CapturedTextureNativeDetail::EndFrame(false);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
            for (;;)
            {
                ImageCaptureService::Tick();
                { std::lock_guard lock(result->_mutex); if (result->_image) return result->_image; }
                const auto status = ImageCaptureService::GetStatus(session);
                if (status._state == EImageCaptureState::kFailed) throw std::runtime_error(status._error);
                RequirePool(std::chrono::steady_clock::now() < deadline, "Actual live format shader output readback timed out");
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }

        inline std::array<f32, 4> SubresourceExpected(bool packed, u32 phase, u32 mip, u32 layer, u32 quadrant)
        {
            return {(phase == 0u ? 0.25f : 1.0f) + mip * 0.125f + layer * 0.0625f + quadrant * 0.03125f,
                (mip + 1u) * 0.25f, (layer + 1u) * 0.125f, packed || phase == 0u ? 1.0f : 0.5f};
        }

        inline void FillSubresources(CommandBuffer &command, RenderTexture &texture, bool packed, bool single_layer, u32 phase)
        {
            command.RecordNativeCallback([handle = texture.Handle(), packed, single_layer, phase](RHICommandBuffer *rhi)
            {
                auto *source = dynamic_cast<Texture *>(GpuResourceRegistry::Get().Resolve(handle));
                RequirePool(source != nullptr, "Subresource fixture source lifetime expired");
                auto *native = source->NativeResource().As<ID3D12Resource>();
                RequirePool(native != nullptr, "Subresource fixture native resource is missing");
                const auto desc = native->GetDesc();
                RequirePool(desc.Format == (packed ? DXGI_FORMAT_R11G11B10_FLOAT : DXGI_FORMAT_R32G32B32A32_FLOAT) && desc.MipLevels == 3u &&
                    desc.DepthOrArraySize == (packed ? 6u : single_layer ? 1u : 2u),
                    "Subresource fixture native mip/layer/format differs from its oracle");
                auto *command = static_cast<RHI::DX12::D3DCommandBuffer *>(rhi);
                Microsoft::WRL::ComPtr<ID3D12Device> device;
                RequirePool(SUCCEEDED(command->NativeCmdList()->GetDevice(IID_PPV_ARGS(&device))), "Subresource fixture native device is missing");
                D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
                heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
                heap_desc.NumDescriptors = desc.MipLevels * desc.DepthOrArraySize;
                Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
                RequirePool(SUCCEEDED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap))), "Subresource fixture RTV heap creation failed");
                command->RetainPipelineObject(heap.Get());
                command->RetainResource(native);
                const auto increment = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
                const auto first = heap->GetCPUDescriptorHandleForHeapStart();
                for (u32 layer = 0u; layer < desc.DepthOrArraySize; ++layer)
                    for (u32 mip = 0u; mip < desc.MipLevels; ++mip)
                    {
                        const auto subresource = mip + layer * desc.MipLevels;
                        const LONG extent = static_cast<LONG>(kExtent >> mip);
                        D3D12_RENDER_TARGET_VIEW_DESC view{};
                        view.Format = desc.Format;
                        view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
                        view.Texture2DArray.MipSlice = mip;
                        view.Texture2DArray.FirstArraySlice = layer;
                        view.Texture2DArray.ArraySize = 1u;
                        const D3D12_CPU_DESCRIPTOR_HANDLE rtv{first.ptr + static_cast<SIZE_T>(subresource) * increment};
                        device->CreateRenderTargetView(native, &view, rtv);
                        source->RequireState(rhi, EResourceState::kRenderTarget, subresource);
                        for (u32 quadrant = 0u; quadrant < 4u; ++quadrant)
                        {
                            const auto color = SubresourceExpected(packed, phase, mip, layer, quadrant);
                            const LONG left = static_cast<LONG>(quadrant & 1u) * (extent / 2);
                            const LONG top = static_cast<LONG>(quadrant >> 1u) * (extent / 2);
                            const D3D12_RECT rect{left, top, left + extent / 2, top + extent / 2};
                            command->NativeCmdList()->ClearRenderTargetView(rtv, color.data(), 1u, &rect);
                        }
                    }
            });
        }

        inline u64 CheckSubresource(const CapturedTexturePixels &pixels, bool packed, u32 phase, u32 mip, u32 layer,
            const char *source, const char *path, std::ofstream &observations)
        {
            const auto extent = kExtent >> mip;
            RequirePool(pixels._width == extent && pixels._height == extent && pixels._rgba.size() == extent * extent * 4u,
                "Live subresource preview selected the wrong mip dimensions");
            for (u32 y = 0u; y < extent; ++y)
                for (u32 x = 0u; x < extent; ++x)
                {
                    const auto quadrant = (x >= extent / 2u ? 1u : 0u) + (y >= extent / 2u ? 2u : 0u);
                    const auto expected = SubresourceExpected(packed, phase, mip, layer, quadrant);
                    for (u32 channel = 0u; channel < 4u; ++channel)
                    {
                        const auto actual = pixels._rgba[(static_cast<size_t>(y) * extent + x) * 4u + channel];
                        observations << source << ',' << path << ',' << phase << ',' << mip << ',' << layer << ','
                            << x << ',' << y << ',' << channel << std::format(",{:.9g},{:.9g}\n", expected[channel], actual);
                        if (!std::isfinite(actual) || std::abs(actual - expected[channel]) > 0.000001f)
                        {
                            observations.flush();
                            throw std::runtime_error(std::format("Subresource preview oracle failure: source={} path={} phase={} mip={} layer={} "
                                "x={} y={} channel={} expected={:.9g} actual={:.9g}", source, path, phase, mip, layer, x, y, channel,
                                expected[channel], actual));
                        }
                    }
                }
            observations.flush();
            return extent * extent;
        }

        struct SubresourceStatistics { u32 _cases = 0u, _captured_images = 0u, _live_images = 0u; u64 _verified_texels = 0u; };

        inline SubresourceStatistics RunSubresources(const std::filesystem::path &directory)
        {
            auto &context = GraphicsContext::Get();
            std::ofstream observations(directory / "format-preview-subresources.csv");
            observations << "source,path,phase,mip,layer,x,y,channel,expected,actual\n";
            SubresourceStatistics stats;
            Camera camera;
            for (u32 selector = 0u; selector < 8u; ++selector)
            {
                const bool packed = selector == 6u;
                const bool single_import = selector == 7u;
                const char *source_label = packed ? "R11Cube" : single_import ? "RGBA32SingleImport" : "RGBA32Array";
                const u32 mip = packed || single_import ? 1u : selector % 3u, layer = packed ? 4u : single_import ? 0u : selector / 3u;
                const auto extent = kExtent >> mip;
                const u64 view_id = 801u + selector;
                LOG_INFO("[FormatPreviewFixture] subresource begin source={} mip={} layer={}", source_label, mip, layer);
                Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
                FrameCaptureOptions options;
                options._output_mode = EFrameCaptureOutputMode::kFullOutputHistory;
                for (bool output : {false, true})
                {
                    CapturedTextureSelection selection;
                    selection._view_id = view_id;
                    selection._pass_record_index = 1u;
                    selection._access_index = 0u;
                    selection._is_output = output;
                    selection._mip_level = mip;
                    selection._array_slice = layer;
                    selection._expected_pass_name = "Subresource overwrite";
                    selection._expected_resource_name = "Subresource source";
                    options._texture_selections.push_back(selection);
                }
                FrameCaptureService::RequestCapture(options);
                const auto frame = context.GetFrameCount();
                FrameCaptureService::BeginFrame(frame);
                RDG::RenderGraph graph;
                graph.CreateResource(TextureDesc(1u, 1u, ERenderTargetFormat::kRGBAFloat), "Reserved subresource fixture handle");
                TextureDesc desc(kExtent, kExtent, packed ? ERenderTargetFormat::kDefaultHDR : ERenderTargetFormat::kRGBAFloat,
                    packed ? ETextureDimension::kCube : ETextureDimension::kTex2DArray);
                desc._mip_num = 3u;
                desc._array_size = packed || single_import ? 1u : 2u;
                desc._is_linear = true;
                const auto imported = single_import ? RenderTexture::Create(desc, "Subresource source") : Ref<RenderTexture>{};
                RequirePool(!single_import || imported != nullptr, "Single-layer imported array allocation returned no texture");
                auto source = imported ? graph.Import(imported.get()) : graph.CreateResource(desc, "Subresource source");
                if (single_import)
                {
                    const auto request = graph.GetTextureCreateDesc(source);
                    RequirePool(TextureDimensionFromPoolKey(request._key) == ETextureDimension::kTex2DArray &&
                        request._key._resource._array_layers == 1u && imported->GetPhysicalTextureDesc()._array_layers == 1u,
                        "Imported single-layer array lost its canonical view topology or physical layer count");
                }
                std::array<RDG::RGHandle, 2> outputs;
                for (u32 phase = 0u; phase < 2u; ++phase)
                    graph.AddPass(phase == 0u ? "Subresource initialize" : "Subresource overwrite", RDG::PassDesc{},
                        [&](RDG::RenderGraphBuilder &builder)
                        {
                            if (phase != 0u) builder.Read(source, Render::EResourceUsage::kWriteRTV);
                            source = builder.WriteAfter(source, Render::EResourceUsage::kWriteRTV);
                            outputs[phase] = source;
                        }, [packed, single_import, phase, &outputs](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
                        { FillSubresources(*command, *pass_graph.Resolve<RenderTexture>(outputs[phase]), packed, single_import, phase); });
                RenderGraphTextureDebugger before, after;
                before.SetDebugTexturePreviewRequest(view_id, "Subresource source", 1u, "Subresource overwrite", 0u, 0u, false, mip, layer);
                after.SetDebugTexturePreviewRequest(view_id, "Subresource source", 1u, "Subresource overwrite", 0u, 0u, true, mip, layer);
                before.Record(camera, view_id, graph, context, frame);
                after.Record(camera, view_id, graph, context, frame);
                const auto before_preview = before.GetDebugTexturePreview(), after_preview = after.GetDebugTexturePreview();
                RequirePool(before_preview && after_preview && before_preview != after_preview, "Live subresource boundary preview was rejected");
                RenderPassContext pass_context{};
                pass_context._frame._frame_index = frame;
                pass_context._view._view_id = view_id;
                RequirePool(graph.Execute(context, pass_context), "Live subresource graph failed to execute");
                graph.EndFrame();
                CapturedTextureNativeDetail::EndFrame(false);
                const auto capture = FrameCaptureService::LatestCapture();
                RequirePool(capture && capture->Graphs().size() == 1u && capture->CapturedImages().size() == 2u,
                    "Subresource capture omitted a selected boundary");
                u32 boundaries = 0u;
                for (const auto &result : CapturedTextureNativeDetail::WaitForImages(capture))
                {
                    const auto &identity = result._identity;
                    RequirePool(result._status == ECapturedTextureStatus::kReady && result._pixels && identity._frame_index == frame &&
                        identity._view_id == view_id && identity._mip_level == mip && identity._array_slice == layer &&
                        identity._resource_handle == outputs[identity._is_output ? 1u : 0u], "Subresource captured identity or source image is wrong");
                    const auto boundary = identity._is_output ? 2u : 1u;
                    RequirePool((boundaries & boundary) == 0u, "Subresource capture repeated the same boundary");
                    boundaries |= boundary;
                    stats._verified_texels += CheckSubresource(*result._pixels, packed, identity._is_output ? 1u : 0u, mip, layer,
                        source_label, "Captured", observations);
                    ++stats._captured_images;
                }
                RequirePool(boundaries == 3u, "Subresource capture did not include Before and After");
                for (u32 phase = 0u; phase < 2u; ++phase)
                {
                    const auto image = ReadPreview(phase == 0u ? *before_preview : *after_preview);
                    RequirePool(image->_format == EALGFormat::kALGFormatR32G32B32A32_FLOAT && image->_sub_resources.size() == 1u,
                        "Live subresource target is not RGBA32Float");
                    const auto &rows = image->_sub_resources.front();
                    RequirePool(rows._width == extent && rows._height == extent && rows._row_pitch == extent * 4u * sizeof(f32) &&
                        rows._data_size == extent * extent * 4u * sizeof(f32), "Live subresource readback dimensions or rows differ");
                    CapturedTexturePixels pixels;
                    pixels._width = pixels._height = extent;
                    pixels._rgba.resize(extent * extent * 4u);
                    std::memcpy(pixels._rgba.data(), rows._data, rows._data_size);
                    stats._verified_texels += CheckSubresource(pixels, packed, phase, mip, layer, source_label, "LiveShader", observations);
                    ++stats._live_images;
                }
                ++stats._cases;
                LOG_INFO("[FormatPreviewFixture] subresource verified source={} mip={} layer={}", source_label, mip, layer);
            }
            return stats;
        }
    }

    // RhiValidation compiles the same production Debugger.cpp directly because its Engine-owned class is intentionally not DLL-exported.
    // This proves that production native recording/shader path; Renderer integration remains a separate real Editor UI check.
    inline void RunGraphicsAnalyzerFormatValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG) && AILU_ENABLE_FRAME_DEBUGGER
        using namespace GraphicsAnalyzerFormatDetail;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<RHI::DX12::D3DContext &>(context);
        const bool previous_jobs = g_engine_config.enable_graphics_job;
        struct Restore
        {
            bool _jobs;
            ~Restore() { Application::Get().SetMultiThreadRendering(false); g_engine_config.enable_graphics_job = _jobs; }
        } restore{previous_jobs};
        Application::Get().SetMultiThreadRendering(false);
        g_engine_config.enable_graphics_job = false;
        CapturedTextureNativeDetail::EndFrame(false);
        const auto defaults = Application::Get().GetRenderDefaults();
        auto *blit = defaults ? defaults->BlitMaterial().get() : nullptr;
        RequirePool(blit && blit->GetShader() && blit->GetShader()->Compile(EShaderCompilePolicy::kForceCompile),
            "Production live format preview shader failed to compile");
        RequirePool(blit->IsReadyForDraw(2u) && blit->IsReadyForDraw(3u), "Production live 2D/array format preview shader pass is not ready");
        std::ofstream observations(directory / "format-preview-pixels.csv");
        observations << "format,path,phase,x,y,channel,expected,actual\n";
        std::ofstream srgb_observations(directory / "format-preview-srgb-code-ulp.csv");
        srgb_observations << "phase,x,y,channel,source_code,ideal_linear,actual_linear,roundtrip_code,code_ulp,sdk_limit,exact_endpoint,accepted\n";
        std::ofstream srgb_controls(directory / "format-preview-srgb-controls.csv");
        SrgbStatistics srgb_stats;
        srgb_stats._negative_controls = CheckSrgbControls(srgb_controls);
        std::ofstream capabilities(directory / "format-preview-capabilities.csv");
        capabilities << "format,native_format,native_support1,logical_format,frame,execution,resource_id,before_version,after_version\n";
        u32 captured_images = 0u, live_images = 0u;
        u64 verified_texels = 0u;
        Camera camera;
        for (u32 format_index = 0u; format_index < kFormats.size(); ++format_index)
        {
            const auto format = kFormats[format_index];
            D3D12_FEATURE_DATA_FORMAT_SUPPORT native_support{format._native};
            const auto required = D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_RENDER_TARGET | D3D12_FORMAT_SUPPORT1_SHADER_LOAD;
            RequirePool(SUCCEEDED(native_context.GetDevice()->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &native_support,
                sizeof(native_support))) && (native_support.Support1 & required) == required,
                "Format fixture device lacks real typed SRV load or render-target support");
            RHI::FormatCapabilities caps;
            RequirePool(context.Device().QueryFormat(format._logical, RHI::ETextureDimension::k2D, RHI::EFormatAspect::kColor, caps) ==
                RHI::EFormatStatus::kSuccess && caps._shader_load && caps._color_attachment,
                "Format fixture RHI capability query rejected a supported source");
            LOG_INFO("[FormatPreviewFixture] begin format={}", format._name);
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            const u64 view_id = 701u + format_index;
            FrameCaptureOptions options;
            options._output_mode = EFrameCaptureOutputMode::kFullOutputHistory;
            for (bool output : {false, true})
            {
                CapturedTextureSelection selection;
                selection._view_id = view_id;
                selection._pass_record_index = 1u;
                selection._access_index = 0u;
                selection._is_output = output;
                selection._expected_pass_name = "Format overwrite";
                selection._expected_resource_name = "Format source";
                options._texture_selections.push_back(selection);
            }
            FrameCaptureService::RequestCapture(options);
            const auto frame = context.GetFrameCount();
            FrameCaptureService::BeginFrame(frame);
            RDG::RenderGraph graph;
            graph.CreateResource(TextureDesc(1u, 1u, ERenderTargetFormat::kRGBAFloat), "Reserved format fixture handle");
            TextureDesc desc(kExtent, kExtent, ERenderTargetFormat::kRGBAFloat);
            desc._format = format._legacy;
            desc._is_linear = true;
            auto source = graph.CreateResource(desc, "Format source");
            std::array<RDG::RGHandle, 2> outputs;
            for (u32 phase = 0u; phase < 2u; ++phase)
                graph.AddPass(phase == 0u ? "Format initialize" : "Format overwrite", RDG::PassDesc{},
                    [&](RDG::RenderGraphBuilder &builder)
                    {
                        if (phase != 0u) builder.Read(source, Render::EResourceUsage::kWriteRTV);
                        source = builder.WriteAfter(source, Render::EResourceUsage::kWriteRTV);
                        outputs[phase] = source;
                    }, [format, phase, &outputs](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
                    { Fill(*command, *pass_graph.Resolve<RenderTexture>(outputs[phase]), format, phase); });
            RenderGraphTextureDebugger before, after;
            before.SetDebugTexturePreviewRequest(view_id, "Format source", 1u, "Format overwrite", 0u, 0u, false);
            after.SetDebugTexturePreviewRequest(view_id, "Format source", 1u, "Format overwrite", 0u, 0u, true);
            before.Record(camera, view_id, graph, context, frame);
            after.Record(camera, view_id, graph, context, frame);
            const auto before_preview = before.GetDebugTexturePreview(), after_preview = after.GetDebugTexturePreview();
            RequirePool(before_preview && after_preview && before_preview != after_preview, "Production live debugger did not create both boundary targets");
            RequirePool(before_preview->GetPhysicalTextureDesc()._format == RHI::EPixelFormat::kRGBA32Float &&
                after_preview->GetPhysicalTextureDesc()._format == RHI::EPixelFormat::kRGBA32Float,
                "Live format preview did not preserve HDR/normalized values in an RGBA32Float target");
            RenderPassContext pass_context{};
            pass_context._frame._frame_index = frame;
            pass_context._view._view_id = view_id;
            RequirePool(graph.Execute(context, pass_context), "Format preview graph failed to compile or record");
            graph.EndFrame();
            CapturedTextureNativeDetail::EndFrame(false);
            const auto capture = FrameCaptureService::LatestCapture();
            RequirePool(capture && capture->Graphs().size() == 1u && capture->CapturedImages().size() == 2u,
                "Format capture did not retain exactly the selected two boundary slots");
            u32 captured_boundaries = 0u;
            for (const auto &result : CapturedTextureNativeDetail::WaitForImages(capture))
            {
                const auto &identity = result._identity;
                RequirePool(result._status == ECapturedTextureStatus::kReady && result._pixels && identity._frame_index == frame &&
                    identity._view_id == view_id && identity._pass_record_index == 1u && identity._access_index == 0u &&
                    identity._mip_level == 0u && identity._array_slice == 0u &&
                    identity._resource_handle == outputs[identity._is_output ? 1u : 0u], "Format captured result lost pixels or boundary identity");
                verified_texels += Check(*result._pixels, format, identity._is_output ? 1u : 0u, "Captured", observations, srgb_observations, srgb_stats);
                const u32 boundary = identity._is_output ? 2u : 1u;
                RequirePool((captured_boundaries & boundary) == 0u, "Format capture duplicated a boundary instead of capturing Before and After");
                captured_boundaries |= boundary;
                ++captured_images;
            }
            RequirePool(captured_boundaries == 3u, "Format capture omitted a Before/After result");
            for (u32 phase = 0u; phase < 2u; ++phase)
            {
                const auto image = ReadPreview(phase == 0u ? *before_preview : *after_preview);
                RequirePool(image->_format == EALGFormat::kALGFormatR32G32B32A32_FLOAT && image->_sub_resources.size() == 1u,
                    "Actual live shader output readback has the wrong native representation");
                const auto &rows = image->_sub_resources.front();
                RequirePool(rows._width == kExtent && rows._height == kExtent && rows._row_pitch == kExtent * 4u * sizeof(f32) &&
                    rows._data_size == kExtent * kExtent * 4u * sizeof(f32), "Actual live shader output readback has incomplete rows");
                CapturedTexturePixels pixels;
                pixels._width = pixels._height = kExtent;
                pixels._rgba.resize(kExtent * kExtent * 4u);
                std::memcpy(pixels._rgba.data(), rows._data, rows._data_size);
                verified_texels += Check(pixels, format, phase, "LiveShader", observations, srgb_observations, srgb_stats);
                ++live_images;
            }
            capabilities << format._name << ',' << static_cast<u32>(format._native) << ',' << static_cast<u32>(native_support.Support1) << ','
                << static_cast<u32>(format._logical) << ',' << frame << ',' << capture->Graphs().front()->_execution_id << ',' << outputs[0]._id << ','
                << outputs[0]._version << ',' << outputs[1]._version << '\n';
            capabilities.flush();
            LOG_INFO("[FormatPreviewFixture] verified format={} captured=2 live_shader=2", format._name);
        }
        const auto subresources = RunSubresources(directory);
        FrameCaptureService::CancelCapture();
        CapturedTextureNativeDetail::EndFrame(false);
        ImageCaptureService::Tick();
        std::ofstream(directory / "format-preview.json") << "{\"status\":\"PASS\",\"formats\":" << kFormats.size() <<
            ",\"captured_images\":" << captured_images << ",\"live_shader_images\":" << live_images << ",\"verified_texels\":" << verified_texels <<
            ",\"before_after\":true,\"typed_srv_actual_shader_output\":true,\"r32_negative_and_hdr\":true,\"srgb_raw_byte_upload\":true,"
            "\"tolerance\":0.000001,\"srgb_live_rgb_policy\":{\"sdk_constant\":\"D3D12_SRGB_TO_FLOAT_TOLERANCE_IN_ULP\",\"code_ulp_limit\":" <<
            D3D12_SRGB_TO_FLOAT_TOLERANCE_IN_ULP << ",\"measured_without_integer_rounding\":true,\"exact_endpoints\":true,\"live_rgb_channels\":" <<
            srgb_stats._live_rgb_channels << ",\"exact_endpoint_channels\":" << srgb_stats._exact_endpoint_channels << ",\"max_observed_code_ulp\":" <<
            srgb_stats._max_code_ulp << ",\"negative_controls_rejected\":" << srgb_stats._negative_controls <<
            ",\"negative_controls\":[\"double_decode\",\"no_decode\",\"zero_value\",\"wrong_zero_endpoint\",\"wrong_one_endpoint\"],"
            "\"captured_cpu_alpha_and_other_channels_abs_tolerance\":0.000001},\"subresources\":{\"cases\":" << subresources._cases <<
            ",\"captured_images\":" << subresources._captured_images <<
            ",\"live_shader_images\":" << subresources._live_images << ",\"verified_texels\":" << subresources._verified_texels <<
            ",\"array_mips\":3,\"array_slices\":2,\"cube_mip\":1,\"cube_face\":4,\"imported_single_layer_array_mip\":1},"
            "\"method\":\"production Debugger.cpp compiled in test target; actual Renderer UI integration checked separately\"}\n";
#else
        (void)directory;
        throw std::runtime_error("FORMAT-PREVIEW requires Debug with AILU_ENABLE_FRAME_DEBUGGER");
#endif
    }
}
