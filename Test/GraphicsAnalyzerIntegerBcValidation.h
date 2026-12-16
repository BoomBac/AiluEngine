#include "Framework/Common/Log.h"
#include <fstream>
#include <limits>
#include <cstring>
#include <algorithm>
#include "Render/Shader.h"
#include "Render/GpuResourceRegistry.h"
#pragma once

#include "FrameResourceValidation.h"
#include "GraphicsAnalyzerFormatValidation.h"
#include "Render/LegacyFormat.h"
#include <bit>

namespace Ailu::Tests
{
    namespace GraphicsAnalyzerIntegerBcDetail
    {
        using namespace Render;
        using namespace Render::FrameDebugger;
        using RHI::EPixelFormat;

        struct Case
        {
            EPixelFormat _format;
            u32 _bits, _channels;
            bool _signed = false, _bc = false, _array = false, _cube = false;
            u32 _mip = 0u, _layer = 0u;
        };

        inline Vector<Case> Cases()
        {
            Vector<Case> result;
            using enum EPixelFormat;
            for (const auto &entry : std::array<Case, 21>{{
                {kR8Uint, 8, 1}, {kRG8Uint, 8, 2}, {kRGBA8Uint, 8, 4}, {kR16Uint, 16, 1}, {kRG16Uint, 16, 2}, {kRGBA16Uint, 16, 4},
                {kR32Uint, 32, 1}, {kRG32Uint, 32, 2}, {kRGB32Uint, 32, 3}, {kRGBA32Uint, 32, 4}, {kRGB10A2Uint, 10, 4},
                {kR8Sint, 8, 1, true}, {kRG8Sint, 8, 2, true}, {kRGBA8Sint, 8, 4, true}, {kR16Sint, 16, 1, true},
                {kRG16Sint, 16, 2, true}, {kRGBA16Sint, 16, 4, true}, {kR32Sint, 32, 1, true}, {kRG32Sint, 32, 2, true},
                {kRGB32Sint, 32, 3, true}, {kRGBA32Sint, 32, 4, true}
            }}) result.push_back(entry);
            result.push_back({kR32Uint, 32, 1, false, false, true, false, 1, 1});
            result.push_back({kR32Sint, 32, 1, true, false, true, false, 1, 1});
            for (auto format : {kBC1Unorm, kBC1UnormSrgb, kBC2Unorm, kBC2UnormSrgb, kBC3Unorm, kBC3UnormSrgb, kBC4Unorm, kBC4Snorm,
                kBC5Unorm, kBC5Snorm, kBC6HUfloat, kBC6HSfloat, kBC7Unorm, kBC7UnormSrgb})
                result.push_back({format, 0, RHI::GetFormatInfo(format)._channel_count, false, true, false, false, 1, 0});
            result.push_back({kBC1Unorm, 0, 4, false, true, false, true, 1, 4});
            result.push_back({kBC7Unorm, 0, 4, false, true, false, true, 1, 4});
            result.push_back({kBC1Unorm, 0, 4, false, true, false, true, 2, 5});
            return result;
        }

        inline u32 Bits(const Case &entry, u32 channel) { return entry._format == EPixelFormat::kRGB10A2Uint && channel == 3u ? 2u : entry._bits; }
        inline u32 Unsigned(const Case &entry, u32 phase, u32 mip, u32 layer, u32 quadrant, u32 channel)
        {
            if (channel >= entry._channels) return channel == 3u ? 1u : 0u;
            const u32 index = (quadrant + phase + mip + layer + channel) % 4u, bits = Bits(entry, channel);
            const u32 maximum = bits == 32u ? 0xffffffffu : (1u << bits) - 1u;
            return bits == 32u ? std::array<u32, 4>{0u, 16777217u, 2147483649u, 0xffffffffu}[index] :
                std::array<u32, 4>{0u, 1u, (maximum >> 1u) + 1u, maximum}[index];
        }
        inline i32 Signed(const Case &entry, u32 phase, u32 mip, u32 layer, u32 quadrant, u32 channel)
        {
            if (channel >= entry._channels) return channel == 3u ? 1 : 0;
            const u32 index = (quadrant + phase + mip + layer + channel) % 4u;
            if (entry._bits == 32u) return std::array<i32, 4>{std::numeric_limits<i32>::min(), -16777217, 16777217, 2147483647}[index];
            const i32 half = 1 << (entry._bits - 1u);
            return std::array<i32, 4>{-half, -1, 1, half - 1}[index];
        }

        inline std::array<u8, 16> Block(const Case &entry, bool zero)
        {
            std::array<u8, 16> result{};
            using enum EPixelFormat;
            switch (entry._format)
            {
            case kBC1Unorm: case kBC1UnormSrgb: if (!zero) { result[1] = 0xf8u; } break;
            case kBC2Unorm: case kBC2UnormSrgb:
                if (!zero) { std::fill_n(result.begin(), 8u, 0x88u); result[8] = 0xe0u; result[9] = 7u; } break;
            case kBC3Unorm: case kBC3UnormSrgb: if (!zero) { result[0] = 64u; result[9] = 0xf8u; } break;
            case kBC4Unorm: if (!zero) result[0] = 128u; break;
            case kBC4Snorm: if (!zero) { result[0] = 0x80u; result[1] = 0x7fu; } break;
            case kBC5Unorm: if (!zero) { result[0] = 64u; result[8] = 128u; } break;
            case kBC5Snorm: if (!zero) { result[0] = 0x80u; result[1] = 0x7fu; result[8] = 64u; } break;
            case kBC6HUfloat:
                result = zero ? std::array<u8, 16>{3u} :
                    std::array<u8, 16>{0xe3u, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 0xffu, 1u}; break;
            case kBC6HSfloat:
                result = zero ? std::array<u8, 16>{3u} : std::array<u8, 16>{3u, 0x40u, 0u, 1u, 4u, 0x10u, 0x40u, 0u, 1u}; break;
            case kBC7Unorm: case kBC7UnormSrgb:
                result = zero ? std::array<u8, 16>{0x40u} :
                    std::array<u8, 16>{0x40u, 0x20u, 0x10u, 4u, 0x82u, 0x40u, 0xfeu, 0x7fu}; break;
            default: throw std::runtime_error("Missing independent compressed block fixture");
            }
            return result;
        }

        inline std::array<f32, 4> Expected(const Case &entry, u32 phase, u32 mip, u32 layer, u32 quadrant)
        {
            if (!entry._bc)
            {
                std::array<f32, 4> rgba{0, 0, 0, 1};
                for (u32 channel = 0u; channel < entry._channels; ++channel)
                {
                    const f64 span = std::ldexp(1.0, Bits(entry, channel)) - 1.0;
                    rgba[channel] = static_cast<f32>(entry._signed ?
                        (static_cast<f64>(Signed(entry, phase, mip, layer, quadrant, channel)) + std::ldexp(1.0, entry._bits - 1u)) / span :
                        static_cast<f64>(Unsigned(entry, phase, mip, layer, quadrant, channel)) / span);
                }
                if (entry._channels == 1u) rgba[1] = rgba[2] = rgba[0];
                return rgba;
            }
            const bool zero = ((phase + mip + layer) & 1u) != 0u;
            using enum EPixelFormat;
            if (zero)
                return {0, 0, 0, entry._format == kBC2Unorm || entry._format == kBC2UnormSrgb || entry._format == kBC3Unorm ||
                    entry._format == kBC3UnormSrgb || entry._format == kBC7Unorm || entry._format == kBC7UnormSrgb ? 0.0f : 1.0f};
            switch (entry._format)
            {
            case kBC1Unorm: case kBC1UnormSrgb: return {1, 0, 0, 1};
            case kBC2Unorm: case kBC2UnormSrgb: return {0, 1, 0, 8.0f / 15.0f};
            case kBC3Unorm: case kBC3UnormSrgb: return {1, 0, 0, 64.0f / 255.0f};
            case kBC4Unorm: return {128.0f / 255.0f, 128.0f / 255.0f, 128.0f / 255.0f, 1};
            case kBC4Snorm: return {-1, -1, -1, 1};
            case kBC5Unorm: return {64.0f / 255.0f, 128.0f / 255.0f, 0, 1};
            case kBC5Snorm: return {-1, 64.0f / 127.0f, 0, 1};
            case kBC6HUfloat: return {65504, 65504, 65504, 1};
            case kBC6HSfloat: return {-65504, -65504, -65504, 1};
            case kBC7Unorm: return {128.0f / 255.0f, 64.0f / 255.0f, 32.0f / 255.0f, 254.0f / 255.0f};
            case kBC7UnormSrgb: return {0.2158605f, 0.05126946f, 0.014443844f, 254.0f / 255.0f};
            default: throw std::runtime_error("Missing independent compressed pixel expectation");
            }
        }

        inline void Upload(CommandBuffer &command, Texture &texture, Case entry, u32 phase)
        {
            command.RecordNativeCallback([handle = texture.Handle(), entry, phase](RHICommandBuffer *rhi)
            {
                auto *texture = dynamic_cast<Texture *>(GpuResourceRegistry::Get().Resolve(handle));
                RequirePool(texture != nullptr, "Integer/BC queued upload lost its source");
                auto *resource = texture->NativeResource().As<ID3D12Resource>();
                RequirePool(resource != nullptr, "Integer/BC queued upload has no native resource");
                auto *command = static_cast<RHI::DX12::D3DCommandBuffer *>(rhi);
                Microsoft::WRL::ComPtr<ID3D12Device> device;
                RequirePool(SUCCEEDED(command->NativeCmdList()->GetDevice(IID_PPV_ARGS(&device))), "Integer/BC upload device missing");
                const auto desc = resource->GetDesc();
                const UINT count = desc.MipLevels * desc.DepthOrArraySize;
                Vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts(count);
                Vector<UINT> row_counts(count);
                Vector<UINT64> row_sizes(count);
                UINT64 total = 0u;
                device->GetCopyableFootprints(&desc, 0u, count, 0u, layouts.data(), row_counts.data(), row_sizes.data(), &total);
                RequirePool(total > 0u && total < 1024u * 1024u, "Integer/BC fixture upload footprint invalid");
                D3D12_RESOURCE_DESC upload_desc{};
                upload_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                upload_desc.Width = total;
                upload_desc.Height = upload_desc.DepthOrArraySize = upload_desc.MipLevels = 1u;
                upload_desc.SampleDesc.Count = 1u;
                upload_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = D3D12_HEAP_TYPE_UPLOAD;
                Microsoft::WRL::ComPtr<ID3D12Resource> upload;
                RequirePool(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &upload_desc,
                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload))), "Integer/BC upload allocation failed");
                u8 *mapped = nullptr;
                const D3D12_RANGE no_read{0, 0};
                RequirePool(SUCCEEDED(upload->Map(0u, &no_read, reinterpret_cast<void **>(&mapped))), "Integer/BC upload map failed");
                std::memset(mapped, 0, static_cast<size_t>(total));
                const auto &info = RHI::GetFormatInfo(entry._format);
                for (UINT subresource = 0u; subresource < count; ++subresource)
                {
                    const u32 mip = subresource % desc.MipLevels, layer = subresource / desc.MipLevels;
                    const u32 width = std::max(1u, static_cast<u32>(desc.Width) >> mip), height = std::max(1u, desc.Height >> mip);
                    const auto &layout = layouts[subresource];
                    for (u32 y = 0u; y < row_counts[subresource]; ++y)
                    {
                        auto *row = mapped + layout.Offset + static_cast<size_t>(y) * layout.Footprint.RowPitch;
                        if (entry._bc)
                        {
                            const auto block = Block(entry, ((phase + mip + layer) & 1u) != 0u);
                            for (u32 x = 0u; x < (width + 3u) / 4u; ++x)
                                std::memcpy(row + x * info._bytes_per_block, block.data(), info._bytes_per_block);
                        }
                        else for (u32 x = 0u; x < width; ++x)
                        {
                            const u32 quadrant = (x >= width / 2u ? 1u : 0u) + (y >= height / 2u ? 2u : 0u);
                            auto *pixel = row + static_cast<size_t>(x) * info._bytes_per_block;
                            if (entry._format == EPixelFormat::kRGB10A2Uint)
                            {
                                const u32 value = Unsigned(entry, phase, mip, layer, quadrant, 0u) |
                                    (Unsigned(entry, phase, mip, layer, quadrant, 1u) << 10u) |
                                    (Unsigned(entry, phase, mip, layer, quadrant, 2u) << 20u) |
                                    (Unsigned(entry, phase, mip, layer, quadrant, 3u) << 30u);
                                std::memcpy(pixel, &value, sizeof(value));
                            }
                            else for (u32 channel = 0u; channel < entry._channels; ++channel)
                            {
                                const u32 value = entry._signed ? std::bit_cast<u32>(Signed(entry, phase, mip, layer, quadrant, channel)) :
                                    Unsigned(entry, phase, mip, layer, quadrant, channel);
                                std::memcpy(pixel + channel * entry._bits / 8u, &value, entry._bits / 8u);
                            }
                        }
                    }
                }
                upload->Unmap(0u, nullptr);
                command->RetainResource(upload.Get());
                command->RetainResource(resource);
                for (UINT subresource = 0u; subresource < count; ++subresource)
                {
                    D3D12_TEXTURE_COPY_LOCATION from{}, to{};
                    from.pResource = upload.Get(); from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; from.PlacedFootprint = layouts[subresource];
                    to.pResource = resource; to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; to.SubresourceIndex = subresource;
                    texture->RequireState(rhi, EResourceState::kCopyDest, subresource);
                    command->NativeCmdList()->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
                }
            });
        }

        struct SnormEndpointMeasurement { i32 _promoted; f32 _reference, _promoted_float; bool _accepted; };

        inline SnormEndpointMeasurement MeasureSnormEndpoint(i32 endpoint, f32 actual)
        {
            // Microsoft Functional Spec 19.5.2 permits promotion; 19.5.4 defines MSB extension for signed magnitudes.
            // 19.5.10/19.5.12 require exact endpoints. Accept only the two exact float32 candidates, with no added ULP allowance.
            // https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm
            endpoint = std::clamp(endpoint, -127, 127);
            const u32 magnitude = static_cast<u32>(std::abs(endpoint));
            const i32 promoted_magnitude = static_cast<i32>((magnitude << 8u) | (magnitude << 1u) | (magnitude >> 6u));
            const i32 promoted = endpoint < 0 ? -promoted_magnitude : promoted_magnitude;
            const f32 reference = static_cast<f32>(static_cast<f64>(endpoint) / 127.0);
            const f32 promoted_float = static_cast<f32>(static_cast<f64>(promoted) / 32767.0);
            return {promoted, reference, promoted_float, std::isfinite(actual) && (actual == reference || actual == promoted_float)};
        }

        inline u32 CheckSnormEndpointControls(std::ofstream &controls)
        {
            controls << "control,endpoint8,promoted16,reference,promoted_float,actual,expected_accept,actual_accept\n";
            for (i32 endpoint : {-128, -127, -64, 0, 64, 127})
            {
                const auto values = MeasureSnormEndpoint(endpoint, 0.0f);
                for (f32 actual : {values._reference, values._promoted_float})
                {
                    const auto measurement = MeasureSnormEndpoint(endpoint, actual);
                    controls << "normative-positive," << endpoint << ',' << measurement._promoted << std::format(",{:.9g},{:.9g},{:.9g},1,{}\n",
                        measurement._reference, measurement._promoted_float, actual, measurement._accepted);
                    RequirePool(measurement._accepted, "BC SNORM endpoint oracle rejected a normative exact candidate");
                }
            }
            const auto values = MeasureSnormEndpoint(64, 0.0f);
            struct Control { const char *_name; i32 _endpoint; f32 _actual; };
            const std::array<Control, 6> negatives{{
                {"midpoint-is-not-exact", 64, (values._reference + values._promoted_float) * 0.5f},
                {"wrong-unsigned-interpretation", 64, 64.0f / 255.0f}, {"injected-0.001-error", 64, values._reference + 0.001f},
                {"wrong-zero-endpoint", 0, std::nextafter(0.0f, 1.0f)}, {"wrong-one-endpoint", 127, std::nextafter(1.0f, 0.0f)},
                {"wrong-minus-one-endpoint", -127, std::nextafter(-1.0f, 0.0f)}
            }};
            for (const auto &control : negatives)
            {
                const auto measurement = MeasureSnormEndpoint(control._endpoint, control._actual);
                controls << control._name << ',' << control._endpoint << ',' << measurement._promoted << std::format(",{:.9g},{:.9g},{:.9g},0,{}\n",
                    measurement._reference, measurement._promoted_float, control._actual, measurement._accepted);
                controls.flush();
                RequirePool(!measurement._accepted, "BC SNORM endpoint oracle accepted a midpoint, signedness, payload or exact-endpoint error");
            }
            return static_cast<u32>(negatives.size());
        }

        struct Statistics
        {
            u32 _cases = 0, _captured = 0, _live = 0, _snorm_negative_controls = 0;
            u64 _texels = 0, _exact_components = 0, _srgb_channels = 0, _snorm_gpu_channels = 0;
        };

        inline void Check(const CapturedTexturePixels &pixels, const Case &entry, u32 phase, u32 extent, bool live,
            std::ofstream &observations, std::ofstream &snorm_observations, Statistics &stats)
        {
            RequirePool(pixels._width == extent && pixels._height == extent && pixels._rgba.size() == extent * extent * 4u,
                "Integer/BC selected output dimensions are wrong");
            for (u32 y = 0u; y < extent; ++y) for (u32 x = 0u; x < extent; ++x)
            {
                const u32 quadrant = (x >= extent / 2u ? 1u : 0u) + (y >= extent / 2u ? 2u : 0u);
                const auto expected = Expected(entry, phase, entry._mip, entry._layer, quadrant);
                CapturedTexturePixelValue pick;
                String error;
                if (!live)
                    RequirePool(CapturedTextureImage::PickPixel(pixels, x, y, pick, error) && pick._source_format == entry._format &&
                        pick._source_x == x && pick._source_y == y && !pick._is_resampled, "Integer/BC retained pick coordinates/format are wrong");
                for (u32 channel = 0u; channel < 4u; ++channel)
                {
                    const f32 actual = pixels._rgba[(static_cast<size_t>(y) * extent + x) * 4u + channel];
                    bool valid = std::isfinite(actual) && std::abs(actual - expected[channel]) <= 0.000001f;
                    f64 code_ulp = 0.0;
                    if (live && RHI::GetFormatInfo(entry._format)._is_srgb && channel < 3u)
                    {
                        const bool zero = ((phase + entry._mip + entry._layer) & 1u) != 0u;
                        const u8 code = zero ? 0u : entry._format == EPixelFormat::kBC7UnormSrgb ?
                            std::array<u8, 3>{128u, 64u, 32u}[channel] : expected[channel] == 1.0f ? 255u : 0u;
                        const auto measurement = GraphicsAnalyzerFormatDetail::MeasureSrgb(code, actual);
                        valid = measurement._accepted;
                        code_ulp = measurement._code_ulp;
                        ++stats._srgb_channels;
                    }
                    const bool snorm_endpoint = live && ((entry._format == EPixelFormat::kBC4Snorm && channel < 3u) ||
                        (entry._format == EPixelFormat::kBC5Snorm && channel < 2u));
                    if (snorm_endpoint)
                    {
                        const auto block = Block(entry, ((phase + entry._mip + entry._layer) & 1u) != 0u);
                        const auto offset = entry._format == EPixelFormat::kBC5Snorm && channel == 1u ? 8u : 0u;
                        RequirePool(std::all_of(block.begin() + offset + 2u, block.begin() + offset + 8u, [](u8 value) { return value == 0u; }),
                            "BC SNORM endpoint oracle only applies to explicit zero-index literal blocks");
                        const auto endpoint = static_cast<i32>(std::bit_cast<i8>(block[offset]));
                        const auto measurement = MeasureSnormEndpoint(endpoint, actual);
                        valid = measurement._accepted;
                        ++stats._snorm_gpu_channels;
                        snorm_observations << RHI::GetFormatInfo(entry._format)._name << ',' << phase << ',' << entry._mip << ',' <<
                            entry._layer << ',' << x << ',' << y << ',' << channel << ',' << endpoint << ',' << measurement._promoted <<
                            std::format(",{:.9g},{:.9g},{:.9g},{:.12g},{:.12g},{}\n", measurement._reference, measurement._promoted_float, actual,
                                static_cast<f64>(actual) * 127.0 - std::clamp(endpoint, -127, 127),
                                static_cast<f64>(actual) * 32767.0 - measurement._promoted, valid);
                    }
                    if (!live)
                    {
                        if (entry._bc)
                            valid &= pick._kind == ECapturedTextureValueKind::kFloat && std::abs(pick._float[channel] - expected[channel]) <= 0.000001;
                        else
                        {
                            valid &= pick._component_count == entry._channels;
                            if (entry._signed) valid &= pick._kind == ECapturedTextureValueKind::kSint &&
                                pick._sint[channel] == Signed(entry, phase, entry._mip, entry._layer, quadrant, channel);
                            else valid &= pick._kind == ECapturedTextureValueKind::kUint &&
                                pick._uint[channel] == Unsigned(entry, phase, entry._mip, entry._layer, quadrant, channel);
                            ++stats._exact_components;
                        }
                    }
                    observations << RHI::GetFormatInfo(entry._format)._name << ',' << (live ? "Live" : "Captured") << ',' << phase << ',' <<
                        entry._mip << ',' << entry._layer << ',' << x << ',' << y << ',' << channel << std::format(",{:.9g},{:.9g},{:.9g},{}\n",
                            expected[channel], actual, code_ulp, valid);
                    if (!valid)
                    {
                        observations.flush();
                        snorm_observations.flush();
                        throw std::runtime_error(std::format("Integer/BC oracle failed: format={} live={} phase={} mip={} layer={} x={} y={} "
                            "channel={} expected={:.9g} actual={:.9g} code_ulp={:.9g}", RHI::GetFormatInfo(entry._format)._name, live, phase,
                            entry._mip, entry._layer, x, y, channel, expected[channel], actual, code_ulp));
                    }
                }
                ++stats._texels;
            }
            observations.flush();
            snorm_observations.flush();
        }
    }

    inline void RunGraphicsAnalyzerIntegerBcValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG) && AILU_ENABLE_FRAME_DEBUGGER
        using namespace GraphicsAnalyzerIntegerBcDetail;
        auto &context = GraphicsContext::Get();
        Application::Get().SetMultiThreadRendering(false);
        const bool previous_jobs = g_engine_config.enable_graphics_job;
        struct Restore { bool _jobs; ~Restore() { g_engine_config.enable_graphics_job = _jobs; } } restore{previous_jobs};
        g_engine_config.enable_graphics_job = false;
        CapturedTextureNativeDetail::EndFrame(false);
        const auto defaults = Application::Get().GetRenderDefaults();
        auto *blit = defaults ? defaults->BlitMaterial().get() : nullptr;
        RequirePool(blit && blit->GetShader() && blit->GetShader()->Compile(EShaderCompilePolicy::kForceCompile), "Typed preview shader compile failed");
        for (u16 pass = 2u; pass < 8u; ++pass) RequirePool(blit->IsReadyForDraw(pass), "Typed preview shader pass is not ready");
        std::ofstream observations(directory / "integer-bc-pixels.csv");
        observations << "format,path,phase,mip,layer,x,y,channel,expected_display,actual_display,srgb_code_ulp,valid\n";
        Statistics stats;
        std::ofstream snorm_observations(directory / "integer-bc-snorm-endpoints.csv");
        snorm_observations << "format,phase,mip,layer,x,y,channel,endpoint8,promoted16,reference,promoted_float,actual,error_code8,error_code16,accepted\n";
        std::ofstream snorm_controls(directory / "integer-bc-snorm-controls.csv");
        stats._snorm_negative_controls = CheckSnormEndpointControls(snorm_controls);
        Camera camera;
        for (const auto &entry : Cases())
        {
            LOG_INFO("[IntegerBcFixture] case={} format={} array={} cube={} mip={} layer={}", stats._cases,
                RHI::GetFormatInfo(entry._format)._name, entry._array, entry._cube, entry._mip, entry._layer);
            RHI::FormatCapabilities caps;
            RequirePool(context.Device().QueryFormat(entry._format, RHI::ETextureDimension::k2D, RHI::EFormatAspect::kColor, caps) ==
                RHI::EFormatStatus::kSuccess && caps._shader_load, "Typed integer/BC source lacks native shader-load capability");
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            const u32 base_extent = entry._array ? 8u : 4u, extent = base_extent >> entry._mip;
            EALGFormat legacy;
            RequirePool(RHI::FromPixelFormat(entry._format, legacy) == RHI::EFormatStatus::kSuccess, "Typed fixture format has no legacy adapter");
            TextureDesc desc(base_extent, base_extent, ERenderTargetFormat::kRGBAFloat,
                entry._array ? ETextureDimension::kTex2DArray : ETextureDimension::kTex2D);
            desc._format = legacy; desc._mip_num = entry._array || entry._bc ? 3u : 1u; desc._array_size = entry._array ? 2u : 0u;
            desc._is_linear = true;
            Ref<Texture> source;
            if (entry._cube)
                source = CubeMap::Create(4u, true, entry._format == EPixelFormat::kBC7Unorm ? ETextureFormat::kBC7_UNorm : ETextureFormat::kBC1_UNorm,
                    true, false);
            else if (entry._array) source = RenderTexture::Create(desc, "Integer BC source");
            else source = Texture2D::Create(desc);
            RequirePool(source != nullptr, "Typed fixture source allocation failed");
            source->Name("Integer BC source");
            if (!entry._array) source->Apply();
            CapturedTextureNativeDetail::EndFrame(false);
            const u64 view_id = 1101u + stats._cases;
            FrameCaptureOptions options;
            options._output_mode = EFrameCaptureOutputMode::kFullOutputHistory;
            for (bool output : {false, true})
            {
                CapturedTextureSelection selection;
                selection._view_id = view_id; selection._pass_record_index = 1u; selection._access_index = 0u; selection._is_output = output;
                selection._mip_level = entry._mip; selection._array_slice = entry._layer;
                selection._expected_pass_name = "Integer BC overwrite"; selection._expected_resource_name = "Integer BC source";
                options._texture_selections.push_back(selection);
            }
            FrameCaptureService::RequestCapture(options);
            const auto frame = context.GetFrameCount();
            FrameCaptureService::BeginFrame(frame);
            RDG::RenderGraph graph;
            graph.CreateResource(TextureDesc(1u, 1u, ERenderTargetFormat::kRGBAFloat), "Reserved integer BC fixture handle");
            auto texture = graph.Import(source.get());
            std::array<RDG::RGHandle, 2> outputs;
            for (u32 phase = 0u; phase < 2u; ++phase)
                graph.AddPass(phase == 0u ? "Integer BC initialize" : "Integer BC overwrite", RDG::PassDesc{RDG::EPassType::kCopy},
                    [&](RDG::RenderGraphBuilder &builder)
                    {
                        if (phase != 0u) builder.Read(texture, Render::EResourceUsage::kCopyDst);
                        texture = builder.WriteAfter(texture, Render::EResourceUsage::kCopyDst); outputs[phase] = texture;
                    }, [entry, phase, &outputs](RDG::RenderGraph &pass_graph, CommandBuffer *command, const RenderPassContext &)
                    { Upload(*command, *pass_graph.Resolve<Texture>(outputs[phase]), entry, phase); });
            RenderGraphTextureDebugger before, after;
            before.SetDebugTexturePreviewRequest(view_id, "Integer BC source", 1u, "Integer BC overwrite", 0u, 0u, false, entry._mip, entry._layer);
            after.SetDebugTexturePreviewRequest(view_id, "Integer BC source", 1u, "Integer BC overwrite", 0u, 0u, true, entry._mip, entry._layer);
            before.Record(camera, view_id, graph, context, frame);
            after.Record(camera, view_id, graph, context, frame);
            const auto before_preview = before.GetDebugTexturePreview(), after_preview = after.GetDebugTexturePreview();
            RequirePool(before_preview && after_preview, "Typed integer/BC live preview was rejected");
            RenderPassContext pass_context{};
            pass_context._frame._frame_index = frame;
            pass_context._view._view_id = view_id;
            RequirePool(graph.Execute(context, pass_context), "Typed integer/BC graph failed"); graph.EndFrame();
            CapturedTextureNativeDetail::EndFrame(false);
            const auto capture = FrameCaptureService::LatestCapture();
            RequirePool(capture && capture->CapturedImages().size() == 2u, "Typed capture omitted boundary images");
            u32 boundaries = 0u;
            for (const auto &result : CapturedTextureNativeDetail::WaitForImages(capture))
            {
                const auto &identity = result._identity;
                RequirePool(result._status == ECapturedTextureStatus::kReady && result._pixels && identity._frame_index == frame &&
                    identity._view_id == view_id && identity._mip_level == entry._mip && identity._array_slice == entry._layer &&
                    identity._resource_handle == outputs[identity._is_output ? 1u : 0u], "Typed capture image or source identity is wrong");
                const auto bit = identity._is_output ? 2u : 1u;
                RequirePool((boundaries & bit) == 0u, "Typed capture duplicated a boundary"); boundaries |= bit;
                Check(*result._pixels, entry, identity._is_output ? 1u : 0u, extent, false, observations, snorm_observations, stats); ++stats._captured;
            }
            RequirePool(boundaries == 3u, "Typed capture omitted Before/After");
            for (u32 phase = 0u; phase < 2u; ++phase)
            {
                const auto image = GraphicsAnalyzerFormatDetail::ReadPreview(phase == 0u ? *before_preview : *after_preview);
                RequirePool(image->_format == EALGFormat::kALGFormatR32G32B32A32_FLOAT && image->_sub_resources.size() == 1u,
                    "Typed live output is not float display data");
                const auto &rows = image->_sub_resources.front();
                RequirePool(rows._width == extent && rows._height == extent && rows._row_pitch == extent * 16u &&
                    rows._data_size == extent * extent * 16u, "Typed live output footprint is wrong");
                CapturedTexturePixels pixels; pixels._width = pixels._height = extent; pixels._rgba.resize(extent * extent * 4u);
                std::memcpy(pixels._rgba.data(), rows._data, rows._data_size);
                Check(pixels, entry, phase, extent, true, observations, snorm_observations, stats); ++stats._live;
            }
            ++stats._cases;
        }
        FrameCaptureService::CancelCapture(); CapturedTextureNativeDetail::EndFrame(false); ImageCaptureService::Tick();
        std::ofstream(directory / "integer-bc.json") << "{\"status\":\"PASS\",\"integer_formats\":21,\"bc_formats\":14,\"cases\":" << stats._cases <<
            ",\"captured_images\":" << stats._captured << ",\"live_images\":" << stats._live << ",\"verified_texels\":" << stats._texels <<
            ",\"exact_integer_components\":" << stats._exact_components << ",\"srgb_gpu_channels\":" << stats._srgb_channels <<
            ",\"typed_uint_sint\":true,\"bc_cube_face_mip\":true,\"bc_last_1x1\":true,\"no_decoder_oracle\":true,\"raw32_exact\":true,"
            "\"display_tolerance\":0.000001,\"srgb_gpu_code_ulp\":0.5,\"bc45_snorm_endpoint_policy\":{"
            "\"mode\":\"exact float32 SNORM8 or MSB-promoted SNORM16 endpoint\",\"reference_divisor\":127,\"promoted_divisor\":32767,"
            "\"promotion\":\"sign*((m<<8)|(m<<1)|(m>>6)); m=min(abs(endpoint),127)\",\"added_ulp\":0,\"exact_zero_plus_minus_one\":true,"
            "\"spec_sections\":[\"19.5.2\",\"19.5.4\",\"19.5.10\",\"19.5.12\"],"
            "\"source\":\"https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm\",\"gpu_channels\":" << stats._snorm_gpu_channels <<
            ",\"negative_controls_rejected\":" << stats._snorm_negative_controls << ",\"cpu_alpha_other_channels_abs_tolerance\":0.000001}}\n";
#else
        (void)directory;
        throw std::runtime_error("INTEGER-BC requires Debug with AILU_ENABLE_FRAME_DEBUGGER");
#endif
    }
}
