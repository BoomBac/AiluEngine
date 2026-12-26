#include "Framework/Common/Log.h"
#include "Framework/Common/StringUtils.h"
#include "Framework/Common/StringConversion.h"
#include "Framework/Common/Profiler.h"
#include "Assets/TextureImporter.h"
#include "IesPhotometry.h"
#include "pch.h"
#include <DirectXTex.h>
#include <algorithm>
#include <array>
#include "Render/LegacyFormat.h"
#include <ImfChannelList.h>
#include <ImfCompression.h>
#include <ImfFrameBuffer.h>
#include <ImfHeader.h>
#include <ImfInputFile.h>
#include <ImfStdIO.h>
#include <ImfVersion.h>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <vector>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace Ailu
{
    namespace
    {
        const double *GetSrgbToLinearTable()
        {
            static const auto s_srgb_to_linear = []
            {
                std::array<double, 256u> values{};
                for (size_t index = 0u; index < values.size(); ++index)
                {
                    const double encoded = static_cast<double>(index) / 255.0;
                    values[index] = encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
                }
                return values;
            }();
            return s_srgb_to_linear.data();
        }

        u8 EncodeChannel(double value, bool is_srgb)
        {
            if (is_srgb)
            {
                value = 255.0 * (value <= 0.0031308 ? 12.92 * value : 1.055 * std::pow(std::max(value, 0.0), 1.0 / 2.4) - 0.055);
            }
            return static_cast<u8>(std::clamp(std::lround(value), 0l, 255l));
        }

        // Detects zero-alpha transparency and distinguishes cutout masks (low mid-alpha fraction) from soft translucency.
        bool AnalyzeAlphaRgba8(const DirectX::Image &image, bool &out_is_cutout)
        {
            out_is_cutout = false;
            const size_t pixel_count = image.width * image.height;
            if (pixel_count == 0u)
                return false;
            size_t zero_count = 0u;
            size_t opaque_count = 0u;
            size_t mid_count = 0u;
            for (size_t y = 0u; y < image.height; ++y)
            {
                const u8 *row = image.pixels + y * image.rowPitch;
                for (size_t x = 0u; x < image.width; ++x)
                {
                    const u8 alpha = row[x * 4u + 3u];
                    if (alpha == 0u)
                        ++zero_count;
                    else if (alpha == 255u)
                        ++opaque_count;
                    else if (alpha >= 16u && alpha <= 240u)
                        ++mid_count;
                }
            }
            if (zero_count == 0u || opaque_count + mid_count == 0u)
                return false;
            out_is_cutout = (static_cast<double>(mid_count) / static_cast<double>(pixel_count)) < 0.15;
            return true;
        }

        // Multi-source wave BFS fills transparent/fringe pixels with averaged neighbor RGB so linear filtering and BC blocks do not bleed black.
        // For cutout masks, seed only from alpha==255 because many exported grass atlases store blackened RGB on alpha<255 edges.
        void DilateTransparentRgbRgba8(const DirectX::Image &image, bool is_cutout)
        {
            const size_t width = image.width;
            const size_t height = image.height;
            const size_t pixel_count = width * height;
            if (pixel_count == 0u)
                return;
            const u8 seed_alpha_min = is_cutout ? 255u : 1u;
            std::vector<u8> filled(pixel_count, 0u);
            std::vector<u32> frontier;
            std::vector<u32> next_frontier;
            frontier.reserve(pixel_count / 8u);
            next_frontier.reserve(pixel_count / 8u);
            for (size_t y = 0u; y < height; ++y)
            {
                const u8 *row = image.pixels + y * image.rowPitch;
                for (size_t x = 0u; x < width; ++x)
                {
                    const size_t idx = y * width + x;
                    if (row[x * 4u + 3u] >= seed_alpha_min)
                    {
                        filled[idx] = 1u;
                    }
                    else
                    {
                        bool has_solid_neighbor = false;
                        for (int dy = -1; dy <= 1 && !has_solid_neighbor; ++dy)
                        {
                            const ptrdiff_t ny = static_cast<ptrdiff_t>(y) + dy;
                            if (ny < 0 || ny >= static_cast<ptrdiff_t>(height))
                                continue;
                            const u8 *nrow = image.pixels + static_cast<size_t>(ny) * image.rowPitch;
                            for (int dx = -1; dx <= 1; ++dx)
                            {
                                const ptrdiff_t nx = static_cast<ptrdiff_t>(x) + dx;
                                if (nx < 0 || nx >= static_cast<ptrdiff_t>(width))
                                    continue;
                                if (nrow[static_cast<size_t>(nx) * 4u + 3u] >= seed_alpha_min)
                                {
                                    has_solid_neighbor = true;
                                    break;
                                }
                            }
                        }
                        if (has_solid_neighbor)
                        {
                            filled[idx] = 2u;
                            frontier.push_back(static_cast<u32>(idx));
                        }
                    }
                }
            }
            while (!frontier.empty())
            {
                for (const u32 idx : frontier)
                {
                    const size_t x = idx % width;
                    const size_t y = idx / width;
                    u32 sum_r = 0u;
                    u32 sum_g = 0u;
                    u32 sum_b = 0u;
                    u32 count = 0u;
                    for (int dy = -1; dy <= 1; ++dy)
                    {
                        const ptrdiff_t ny = static_cast<ptrdiff_t>(y) + dy;
                        if (ny < 0 || ny >= static_cast<ptrdiff_t>(height))
                            continue;
                        const u8 *nrow = image.pixels + static_cast<size_t>(ny) * image.rowPitch;
                        for (int dx = -1; dx <= 1; ++dx)
                        {
                            const ptrdiff_t nx = static_cast<ptrdiff_t>(x) + dx;
                            if (nx < 0 || nx >= static_cast<ptrdiff_t>(width))
                                continue;
                            const size_t nidx = static_cast<size_t>(ny) * width + static_cast<size_t>(nx);
                            if (filled[nidx] == 1u)
                            {
                                const u8 *np = nrow + static_cast<size_t>(nx) * 4u;
                                sum_r += np[0];
                                sum_g += np[1];
                                sum_b += np[2];
                                ++count;
                            }
                        }
                    }
                    if (count > 0u)
                    {
                        u8 *dst = image.pixels + y * image.rowPitch + x * 4u;
                        dst[0] = static_cast<u8>((sum_r + count / 2u) / count);
                        dst[1] = static_cast<u8>((sum_g + count / 2u) / count);
                        dst[2] = static_cast<u8>((sum_b + count / 2u) / count);
                    }
                }
                next_frontier.clear();
                for (const u32 idx : frontier)
                {
                    filled[idx] = 1u;
                }
                for (const u32 idx : frontier)
                {
                    const size_t x = idx % width;
                    const size_t y = idx / width;
                    for (int dy = -1; dy <= 1; ++dy)
                    {
                        const ptrdiff_t ny = static_cast<ptrdiff_t>(y) + dy;
                        if (ny < 0 || ny >= static_cast<ptrdiff_t>(height))
                            continue;
                        for (int dx = -1; dx <= 1; ++dx)
                        {
                            const ptrdiff_t nx = static_cast<ptrdiff_t>(x) + dx;
                            if (nx < 0 || nx >= static_cast<ptrdiff_t>(width))
                                continue;
                            const size_t nidx = static_cast<size_t>(ny) * width + static_cast<size_t>(nx);
                            if (filled[nidx] == 0u)
                            {
                                filled[nidx] = 2u;
                                next_frontier.push_back(static_cast<u32>(nidx));
                            }
                        }
                    }
                }
                frontier.swap(next_frontier);
            }
        }

        // Generates an RGBA8 mip chain with linear-light alpha-weighted RGB averaging and optional cutout coverage preservation.
        HRESULT GenerateColorMipMapsRgba8(const DirectX::Image &base, bool is_srgb, bool preserve_alpha_coverage,
                                          DirectX::ScratchImage &out_mipmapped)
        {
            const HRESULT init_hr = out_mipmapped.Initialize2D(base.format, base.width, base.height, 1u, 0u);
            if (FAILED(init_hr))
                return init_hr;
            const auto *mip0 = out_mipmapped.GetImage(0u, 0u, 0u);
            if (mip0 == nullptr)
                return E_FAIL;
            for (size_t y = 0u; y < base.height; ++y)
            {
                std::memcpy(mip0->pixels + y * mip0->rowPitch, base.pixels + y * base.rowPitch, base.width * 4u);
            }

            constexpr float kCoverageThreshold = 0.5f;
            float target_coverage = 0.0f;
            if (preserve_alpha_coverage)
            {
                size_t covered = 0u;
                for (size_t y = 0u; y < base.height; ++y)
                {
                    const u8 *row = base.pixels + y * base.rowPitch;
                    for (size_t x = 0u; x < base.width; ++x)
                    {
                        if (static_cast<float>(row[x * 4u + 3u]) / 255.0f >= kCoverageThreshold)
                            ++covered;
                    }
                }
                target_coverage = static_cast<float>(covered) / static_cast<float>(base.width * base.height);
            }

            const double *srgb_to_lin = is_srgb ? GetSrgbToLinearTable() : nullptr;
            const size_t mip_count = out_mipmapped.GetMetadata().mipLevels;
            std::vector<float> mip_alphas;
            for (size_t mip = 1u; mip < mip_count; ++mip)
            {
                const auto *src = out_mipmapped.GetImage(mip - 1u, 0u, 0u);
                const auto *dst = out_mipmapped.GetImage(mip, 0u, 0u);
                if (src == nullptr || dst == nullptr)
                    return E_FAIL;
                const size_t dst_pixels = dst->width * dst->height;
                mip_alphas.resize(dst_pixels);
                for (size_t y = 0u; y < dst->height; ++y)
                {
                    const size_t y0 = (y * src->height) / dst->height;
                    const size_t y1 = std::max(y0 + 1u, ((y + 1u) * src->height) / dst->height);
                    u8 *out_row = dst->pixels + y * dst->rowPitch;
                    for (size_t x = 0u; x < dst->width; ++x)
                    {
                        const size_t x0 = (x * src->width) / dst->width;
                        const size_t x1 = std::max(x0 + 1u, ((x + 1u) * src->width) / dst->width);
                        double w_r = 0.0;
                        double w_g = 0.0;
                        double w_b = 0.0;
                        double sum_r = 0.0;
                        double sum_g = 0.0;
                        double sum_b = 0.0;
                        double sum_a = 0.0;
                        double count = 0.0;
                        for (size_t sy = y0; sy < y1; ++sy)
                        {
                            const u8 *srow = src->pixels + sy * src->rowPitch;
                            for (size_t sx = x0; sx < x1; ++sx)
                            {
                                const u8 *p = srow + sx * 4u;
                                const double r = is_srgb ? srgb_to_lin[p[0]] : static_cast<double>(p[0]);
                                const double g = is_srgb ? srgb_to_lin[p[1]] : static_cast<double>(p[1]);
                                const double b = is_srgb ? srgb_to_lin[p[2]] : static_cast<double>(p[2]);
                                const double a = static_cast<double>(p[3]) / 255.0;
                                w_r += r * a;
                                w_g += g * a;
                                w_b += b * a;
                                sum_r += r;
                                sum_g += g;
                                sum_b += b;
                                sum_a += a;
                                count += 1.0;
                            }
                        }
                        const double inv_weight = sum_a > 1e-6 ? 1.0 / sum_a : 1.0 / std::max(count, 1.0);
                        const double final_r = (sum_a > 1e-6 ? w_r : sum_r) * inv_weight;
                        const double final_g = (sum_a > 1e-6 ? w_g : sum_g) * inv_weight;
                        const double final_b = (sum_a > 1e-6 ? w_b : sum_b) * inv_weight;
                        out_row[x * 4u] = EncodeChannel(final_r, is_srgb);
                        out_row[x * 4u + 1u] = EncodeChannel(final_g, is_srgb);
                        out_row[x * 4u + 2u] = EncodeChannel(final_b, is_srgb);
                        mip_alphas[y * dst->width + x] = static_cast<float>(sum_a / std::max(count, 1.0));
                    }
                }

                float alpha_scale = 1.0f;
                if (preserve_alpha_coverage && dst_pixels >= 16u && target_coverage > 0.0f && target_coverage < 0.999f)
                {
                    float lo = 0.25f;
                    float hi = 8.0f;
                    for (int iter = 0; iter < 14; ++iter)
                    {
                        const float mid = 0.5f * (lo + hi);
                        size_t covered = 0u;
                        for (const float a : mip_alphas)
                        {
                            if (a * mid >= kCoverageThreshold)
                                ++covered;
                        }
                        const float coverage = static_cast<float>(covered) / static_cast<float>(dst_pixels);
                        if (coverage < target_coverage)
                            lo = mid;
                        else
                            hi = mid;
                    }
                    alpha_scale = 0.5f * (lo + hi);
                }
                for (size_t y = 0u; y < dst->height; ++y)
                {
                    u8 *out_row = dst->pixels + y * dst->rowPitch;
                    for (size_t x = 0u; x < dst->width; ++x)
                    {
                        const float scaled = std::clamp(mip_alphas[y * dst->width + x] * alpha_scale, 0.0f, 1.0f);
                        out_row[x * 4u + 3u] = static_cast<u8>(std::clamp(std::lround(scaled * 255.0f), 0l, 255l));
                    }
                }
            }
            return S_OK;
        }

        HRESULT ResizeIntegerRgba8(const DirectX::Image &source, size_t width, size_t height, DirectX::ScratchImage &resized)
        {
            const HRESULT result = resized.Initialize2D(source.format, width, height, 1u, 1u);
            if (FAILED(result))
                return result;
            const bool is_srgb = DirectX::IsSRGB(source.format);
            const double *linear_values = is_srgb ? GetSrgbToLinearTable() : nullptr;
            const size_t block_width = source.width / width, block_height = source.height / height;
            const u64 sample_count = static_cast<u64>(block_width) * block_height;
            const double inverse_count = 1.0 / static_cast<double>(sample_count);
            const auto *destination = resized.GetImage(0u, 0u, 0u);
            const auto encode = [is_srgb, inverse_count](double sum)
            {
                return EncodeChannel(sum * inverse_count, is_srgb);
            };
            // Each input pixel is visited once. Double sums keep full-image reductions stable;
            // alpha is always numeric and RGB is quantized only after the complete linear-light average.
            for (size_t y = 0u; y < height; ++y)
            {
                auto *output = destination->pixels + y * destination->rowPitch;
                for (size_t x = 0u; x < width; ++x)
                {
                    double red = 0.0, green = 0.0, blue = 0.0;
                    u64 alpha = 0u;
                    for (size_t row = 0u; row < block_height; ++row)
                    {
                        const auto *pixel = source.pixels + (y * block_height + row) * source.rowPitch + x * block_width * 4u;
                        for (size_t column = 0u; column < block_width; ++column, pixel += 4u)
                        {
                            red += is_srgb ? linear_values[pixel[0]] : pixel[0];
                            green += is_srgb ? linear_values[pixel[1]] : pixel[1];
                            blue += is_srgb ? linear_values[pixel[2]] : pixel[2];
                            alpha += pixel[3];
                        }
                    }
                    output[x * 4u] = encode(red);
                    output[x * 4u + 1u] = encode(green);
                    output[x * 4u + 2u] = encode(blue);
                    output[x * 4u + 3u] = static_cast<u8>((alpha + sample_count / 2u) / sample_count);
                }
            }
            return S_OK;
        }

        void InitializeWicFactory()
        {
            // Call only after COM initialization. Every DirectXTex WIC user shares the publication gate.
            static std::once_flag s_wic_factory_initialized;
            std::call_once(s_wic_factory_initialized, []
            {
                bool is_wic2 = false;
                if (!DirectX::GetWICFactory(is_wic2))
                    throw std::runtime_error("DirectXTex WIC factory initialization failed");
            });
        }

        bool ReadExrHeader(Imf::IStream &stream, Imf::Header &header, size_t &width, size_t &height)
        {
            char prefix[8]{};
            stream.read(prefix, sizeof(prefix));
            const auto *bytes = reinterpret_cast<const u8 *>(prefix);
            int version = static_cast<int>(static_cast<u32>(bytes[4]) | (static_cast<u32>(bytes[5]) << 8u) |
                (static_cast<u32>(bytes[6]) << 16u) | (static_cast<u32>(bytes[7]) << 24u));
            if (!Imf::isImfMagic(prefix) || Imf::getVersion(version) != 2 || !Imf::supportsFlags(Imf::getFlags(version)) ||
                Imf::isMultiPart(version) || Imf::isNonImage(version))
                return false;
            // Header-only admission must not construct InputFile: it also allocates the chunk offset table.
            header.readFrom(stream, version);
            header.sanityCheck(Imf::isTiled(version), false);
            const auto &window = header.dataWindow();
            const i64 source_width = static_cast<i64>(window.max.x) - window.min.x + 1;
            const i64 source_height = static_cast<i64>(window.max.y) - window.min.y + 1;
            if (source_width <= 0 || source_height <= 0 || source_width > 16384 || source_height > 16384)
                return false;
            const auto &channels = header.channels();
            size_t count = 0u;
            for (auto channel = channels.begin(); channel != channels.end(); ++channel)
            {
                ++count;
                if (channel.channel().xSampling != 1 || channel.channel().ySampling != 1)
                    return false;
            }
            if (count == 0u || count > 4u || (count != 1u &&
                (!channels.findChannel("R") || !channels.findChannel("G") || !channels.findChannel("B"))))
                return false;
            width = static_cast<size_t>(source_width);
            height = static_cast<size_t>(source_height);
            return true;
        }

        HRESULT LoadExr(const WString &source_path, DirectX::ScratchImage &decoded)
        {
            try
            {
                std::ifstream source(std::filesystem::path(source_path), std::ios::binary);
                Imf::StdIFStream stream(source, "external EXR");
                // AssetLoader already bounds worker concurrency. Do not spawn a second codec thread pool.
                size_t width = 0u, height = 0u;
                Imf::Header header;
                if (!ReadExrHeader(stream, header, width, height))
                    return E_INVALIDARG;
                stream.seekg(0u);
                Imf::InputFile file(stream, 0);
                // Public import callers need not own a read lease. Never size from one header and write using a changed window/channel layout.
                if (Imf::isMultiPart(file.version()) || Imf::isNonImage(file.version()) ||
                    file.header().dataWindow() != header.dataWindow() || file.header().channels() != header.channels())
                    return E_FAIL;
                const HRESULT result = decoded.Initialize2D(DXGI_FORMAT_R32G32B32A32_FLOAT, width, height, 1u, 1u);
                if (FAILED(result))
                    return result;
                const auto *image = decoded.GetImage(0u, 0u, 0u);
                const auto &window = file.header().dataWindow();
                const auto &channels = file.header().channels();
                auto channel = channels.begin();
                const bool single_channel = ++channel == channels.end();
                const char *names[] = {"R", "G", "B", "A"};
                Imf::FrameBuffer frame_buffer;
                // Decode directly into the final float image; no intermediate full-size RGBA allocation or HALF quantization.
                for (size_t index = 0u; index < 4u; ++index)
                {
                    if (single_channel && index != 0u)
                        break;
                    frame_buffer.insert(single_channel ? channels.begin().name() : names[index],
                        Imf::Slice::Make(Imf::FLOAT, image->pixels + index * sizeof(float), window,
                            4u * sizeof(float), image->rowPitch, 1, 1, index == 3u ? 1.0 : 0.0));
                }
                file.setFrameBuffer(frame_buffer);
                file.readPixels(window.min.y, window.max.y);
                if (single_channel)
                {
                    // Preserve the existing single-channel contract, including alpha=value.
                    for (size_t y = 0u; y < height; ++y)
                    {
                        auto *row = reinterpret_cast<float *>(image->pixels + y * image->rowPitch);
                        for (size_t x = 0u; x < width; ++x)
                        {
                            row[x * 4u + 1u] = row[x * 4u + 2u] = row[x * 4u + 3u] = row[x * 4u];
                        }
                    }
                }
                return S_OK;
            }
            catch (const std::exception &error)
            {
                decoded.Release();
                LOG_ERROR("EXR decode failed: {}", error.what());
                return E_FAIL;
            }
        }
        HRESULT LoadSourceImage(const WString &source_path, const String &extension, DirectX::ScratchImage &decoded, bool raw_ldr = false)
        {
            CpuDiagnosticScope diagnostic_scope("texture.source_decode");
            PROFILE_BLOCK_CPU("texture.source_decode");
            if (source_path.empty() || source_path.find(L'\0') != WString::npos) return E_INVALIDARG;
            if (extension == ".exr") return LoadExr(source_path, decoded);
            if (extension == ".dds") return DirectX::LoadFromDDSFile(source_path.c_str(), DirectX::DDS_FLAGS_NONE, nullptr, decoded);
            if (extension == ".tga") return DirectX::LoadFromTGAFile(source_path.c_str(), nullptr, decoded);
            if (extension == ".hdr") return DirectX::LoadFromHDRFile(source_path.c_str(), nullptr, decoded);
            if (!raw_ldr)
            {
                // Color space is governed explicitly by TextureImportSetting::_is_srgb during artifact compression/format resolution,
                // never by embedded EXIF/PNG color-space chunks (which would cause DirectX::Convert to linearize data/sRGB textures prematurely).
                return DirectX::LoadFromWICFile(source_path.c_str(), DirectX::WIC_FLAGS_FORCE_RGB | DirectX::WIC_FLAGS_IGNORE_SRGB, nullptr, decoded);
            }
            TextureArtifact rgba;
            if (!TextureImporter::DecodeRgba8(source_path, rgba)) return E_FAIL;
            const HRESULT result = decoded.Initialize2D(DXGI_FORMAT_R8G8B8A8_UNORM, rgba._desc._width, rgba._desc._height, 1u, 1u);
            if (FAILED(result)) return result;
            const auto *image = decoded.GetImage(0u, 0u, 0u);
            const size_t row_size = static_cast<size_t>(rgba._desc._width) * 4u;
            for (u32 row = 0u; row < rgba._desc._height; ++row)
                std::memcpy(image->pixels + row * image->rowPitch, rgba._pixel_data.data() + row * row_size, row_size);
            return S_OK;
        }

        bool IsSingleTexture2D(const DirectX::TexMetadata &meta)
        {
            return meta.dimension == DirectX::TEX_DIMENSION_TEXTURE2D && !meta.IsCubemap() && meta.arraySize == 1u && meta.depth == 1u &&
                   meta.width > 0u && meta.height > 0u && meta.width <= 16384u && meta.height <= 16384u &&
                   meta.mipLevels > 0u && meta.mipLevels <= Render::Texture::MaxMipmapCount(static_cast<u16>(meta.width), static_cast<u16>(meta.height));
        }

        DXGI_FORMAT ResolveFormat(const TextureImportSetting &setting)
        {
            if (setting._compression == ETextureCompression::kNone)
                return setting._content == ETextureContent::kHdr ? DXGI_FORMAT_R32G32B32A32_FLOAT :
                    (setting._is_srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM);
            if (setting._compression == ETextureCompression::kAuto)
            {
                if (setting._content == ETextureContent::kNormal) return DXGI_FORMAT_BC5_UNORM;
                if (setting._content == ETextureContent::kHdr) return DXGI_FORMAT_BC6H_UF16;
                return setting._is_srgb ? DXGI_FORMAT_BC7_UNORM_SRGB : DXGI_FORMAT_BC7_UNORM;
            }
            switch (setting._compression)
            {
                case ETextureCompression::kBc1: return setting._is_srgb ? DXGI_FORMAT_BC1_UNORM_SRGB : DXGI_FORMAT_BC1_UNORM;
                case ETextureCompression::kBc3: return setting._is_srgb ? DXGI_FORMAT_BC3_UNORM_SRGB : DXGI_FORMAT_BC3_UNORM;
                case ETextureCompression::kBc4: return DXGI_FORMAT_BC4_UNORM;
                case ETextureCompression::kBc5: return DXGI_FORMAT_BC5_UNORM;
                case ETextureCompression::kBc6H: return DXGI_FORMAT_BC6H_UF16;
                case ETextureCompression::kBc7: return setting._is_srgb ? DXGI_FORMAT_BC7_UNORM_SRGB : DXGI_FORMAT_BC7_UNORM;
                default: return DXGI_FORMAT_UNKNOWN;
            }
        }
        EALGFormat ToAlgFormat(DXGI_FORMAT format)
        {
            switch (format)
            {
                case DXGI_FORMAT_R32G32B32A32_FLOAT: return EALGFormat::kALGFormatR32G32B32A32_FLOAT;
                case DXGI_FORMAT_R32G32B32A32_UINT: return EALGFormat::kALGFormatR32G32B32A32_UINT;
                case DXGI_FORMAT_R32G32B32A32_SINT: return EALGFormat::kALGFormatR32G32B32A32_SINT;
                case DXGI_FORMAT_R32G32B32_FLOAT: return EALGFormat::kALGFormatR32G32B32_FLOAT;
                case DXGI_FORMAT_R32G32B32_UINT: return EALGFormat::kALGFormatR32G32B32_UINT;
                case DXGI_FORMAT_R32G32B32_SINT: return EALGFormat::kALGFormatR32G32B32_SINT;
                case DXGI_FORMAT_R16G16B16A16_FLOAT: return EALGFormat::kALGFormatR16G16B16A16_FLOAT;
                case DXGI_FORMAT_R16G16B16A16_UNORM: return EALGFormat::kALGFormatR16G16B16A16_UNORM;
                case DXGI_FORMAT_R16G16B16A16_UINT: return EALGFormat::kALGFormatR16G16B16A16_UINT;
                case DXGI_FORMAT_R16G16B16A16_SNORM: return EALGFormat::kALGFormatR16G16B16A16_SNORM;
                case DXGI_FORMAT_R16G16B16A16_SINT: return EALGFormat::kALGFormatR16G16B16A16_SINT;
                case DXGI_FORMAT_R32G32_FLOAT: return EALGFormat::kALGFormatR32G32_FLOAT;
                case DXGI_FORMAT_R32G32_UINT: return EALGFormat::kALGFormatR32G32_UINT;
                case DXGI_FORMAT_R32G32_SINT: return EALGFormat::kALGFormatR32G32_SINT;
                case DXGI_FORMAT_R10G10B10A2_UNORM: return EALGFormat::kALGFormatR10G10B10A2_UNORM;
                case DXGI_FORMAT_R10G10B10A2_UINT: return EALGFormat::kALGFormatR10G10B10A2_UINT;
                case DXGI_FORMAT_R11G11B10_FLOAT: return EALGFormat::kALGFormatR11G11B10_FLOAT;
                case DXGI_FORMAT_R8G8B8A8_UNORM: return EALGFormat::kALGFormatR8G8B8A8_UNORM;
                case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB;
                case DXGI_FORMAT_R8G8B8A8_UINT: return EALGFormat::kALGFormatR8G8B8A8_UINT;
                case DXGI_FORMAT_R8G8B8A8_SNORM: return EALGFormat::kALGFormatR8G8B8A8_SNORM;
                case DXGI_FORMAT_R8G8B8A8_SINT: return EALGFormat::kALGFormatR8G8B8A8_SINT;
                case DXGI_FORMAT_R16G16_FLOAT: return EALGFormat::kALGFormatR16G16_FLOAT;
                case DXGI_FORMAT_R16G16_UNORM: return EALGFormat::kALGFormatR16G16_UNORM;
                case DXGI_FORMAT_R16G16_UINT: return EALGFormat::kALGFormatR16G16_UINT;
                case DXGI_FORMAT_R16G16_SNORM: return EALGFormat::kALGFormatR16G16_SNORM;
                case DXGI_FORMAT_R16G16_SINT: return EALGFormat::kALGFormatR16G16_SINT;
                case DXGI_FORMAT_R32_FLOAT: return EALGFormat::kALGFormatR32_FLOAT;
                case DXGI_FORMAT_R32_UINT: return EALGFormat::kALGFormatR32_UINT;
                case DXGI_FORMAT_R32_SINT: return EALGFormat::kALGFormatR32_SINT;
                case DXGI_FORMAT_R8G8_UNORM: return EALGFormat::kALGFormatR8G8_UNORM;
                case DXGI_FORMAT_R8G8_UINT: return EALGFormat::kALGFormatR8G8_UINT;
                case DXGI_FORMAT_R8G8_SNORM: return EALGFormat::kALGFormatR8G8_SNORM;
                case DXGI_FORMAT_R8G8_SINT: return EALGFormat::kALGFormatR8G8_SINT;
                case DXGI_FORMAT_R16_FLOAT: return EALGFormat::kALGFormatR16_FLOAT;
                case DXGI_FORMAT_R16_UNORM: return EALGFormat::kALGFormatR16_UNORM;
                case DXGI_FORMAT_R16_UINT: return EALGFormat::kALGFormatR16_UINT;
                case DXGI_FORMAT_R16_SNORM: return EALGFormat::kALGFormatR16_SNORM;
                case DXGI_FORMAT_R16_SINT: return EALGFormat::kALGFormatR16_SINT;
                case DXGI_FORMAT_R8_UNORM: return EALGFormat::kALGFormatR8_UNORM;
                case DXGI_FORMAT_R8_UINT: return EALGFormat::kALGFormatR8_UINT;
                case DXGI_FORMAT_R8_SNORM: return EALGFormat::kALGFormatR8_SNORM;
                case DXGI_FORMAT_R8_SINT: return EALGFormat::kALGFormatR8_SINT;
                case DXGI_FORMAT_A8_UNORM: return EALGFormat::kALGFormatA8_UNORM;
                case DXGI_FORMAT_R9G9B9E5_SHAREDEXP: return EALGFormat::kALGFormatR9G9B9E5_SHAREDEXP;
                case DXGI_FORMAT_BC1_UNORM: return EALGFormat::kALGFormatBC1_UNORM;
                case DXGI_FORMAT_BC1_UNORM_SRGB: return EALGFormat::kALGFormatBC1_UNORM_SRGB;
                case DXGI_FORMAT_BC2_UNORM: return EALGFormat::kALGFormatBC2_UNORM;
                case DXGI_FORMAT_BC2_UNORM_SRGB: return EALGFormat::kALGFormatBC2_UNORM_SRGB;
                case DXGI_FORMAT_BC3_UNORM: return EALGFormat::kALGFormatBC3_UNORM;
                case DXGI_FORMAT_BC3_UNORM_SRGB: return EALGFormat::kALGFormatBC3_UNORM_SRGB;
                case DXGI_FORMAT_BC4_UNORM: return EALGFormat::kALGFormatBC4_UNORM;
                case DXGI_FORMAT_BC4_SNORM: return EALGFormat::kALGFormatBC4_SNORM;
                case DXGI_FORMAT_BC5_UNORM: return EALGFormat::kALGFormatBC5_UNORM;
                case DXGI_FORMAT_BC5_SNORM: return EALGFormat::kALGFormatBC5_SNORM;
                case DXGI_FORMAT_B5G6R5_UNORM: return EALGFormat::kALGFormatB5G6R5_UNORM;
                case DXGI_FORMAT_B5G5R5A1_UNORM: return EALGFormat::kALGFormatB5G5R5A1_UNORM;
                case DXGI_FORMAT_B8G8R8A8_UNORM: return EALGFormat::kALGFormatB8G8R8A8_UNORM;
                case DXGI_FORMAT_B8G8R8X8_UNORM: return EALGFormat::kALGFormatB8G8R8X8_UNORM;
                case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return EALGFormat::kALGFormatB8G8R8A8_UNORM_SRGB;
                case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: return EALGFormat::kALGFormatB8G8R8X8_UNORM_SRGB;
                case DXGI_FORMAT_BC6H_UF16: return EALGFormat::kALGFormatBC6H_UF16;
                case DXGI_FORMAT_BC6H_SF16: return EALGFormat::kALGFormatBC6H_SF16;
                case DXGI_FORMAT_BC7_UNORM: return EALGFormat::kALGFormatBC7_UNORM;
                case DXGI_FORMAT_BC7_UNORM_SRGB: return EALGFormat::kALGFormatBC7_UNORM_SRGB;
                default: return EALGFormat::kALGFormatUNKOWN;
            }
        }
        bool BuildArtifact(const DirectX::ScratchImage &image, const TextureImportSetting &setting,
                           DXGI_FORMAT final_format, TextureArtifact &artifact)
        {
            CpuDiagnosticScope diagnostic_scope("texture.pack_artifact");
            const auto &meta = image.GetMetadata();
            artifact = {};
            if (!IsSingleTexture2D(meta)) return false;
            artifact._desc._width = static_cast<u32>(meta.width);
            artifact._desc._height = static_cast<u32>(meta.height);
            artifact._desc._mip_count = static_cast<u16>(meta.mipLevels);
            artifact._desc._array_size = static_cast<u16>(meta.arraySize);
            artifact._desc._format = ToAlgFormat(final_format);
            artifact._desc._dimension = Render::ETextureDimension::kTex2D;
            artifact._desc._is_linear = !setting._is_srgb;
            artifact._desc._is_readable = setting._is_readable;
            if (artifact._desc._format == EALGFormat::kALGFormatUNKOWN) return false;
            for (size_t i = 0u; i < image.GetImageCount(); ++i)
            {
                const auto &source = image.GetImages()[i];
                auto &sub = artifact._subresources.emplace_back();
                sub._offset = artifact._pixel_data.size();
                sub._size = source.slicePitch;
                artifact._pixel_data.insert(artifact._pixel_data.end(), source.pixels, source.pixels + source.slicePitch);
            }
            return true;
        }
        bool ImportIesArtifact(const WString &path, const TextureImportSetting &setting, TextureArtifact &out)
        {
            if (setting._content != ETextureContent::kLightProfile || setting._is_srgb || setting._generate_mipmap ||
                setting._compression != ETextureCompression::kNone || !setting._is_readable || static_cast<size_t>(setting._max_size)<kIesBakeHeight)
            {
                LOG_ERROR(L"IES requires light profile, linear readable RGBA32F, no mips/compression, max size >=1024: {}", path);
                return false;
            }
            std::vector<float> pixels; std::string error;
            if (!DecodeIesLightProfile(std::filesystem::path(path), pixels, error))
            {
                LOG_ERROR("IES decode failed: {}", error);
                return false;
            }
            DirectX::ScratchImage decoded;
            if (FAILED(decoded.Initialize2D(DXGI_FORMAT_R32G32B32A32_FLOAT,kIesBakeWidth,kIesBakeHeight,1u,1u))) return false;
            const auto *dst=decoded.GetImage(0u,0u,0u);
            if (!dst) return false;
            const size_t row_bytes=kIesBakeWidth*4u*sizeof(float);
            if (dst->rowPitch != row_bytes) return false; // canonical tightly-packed header/data layout
            for(size_t y=0;y<kIesBakeHeight;++y)
                std::memcpy(dst->pixels+y*dst->rowPitch,pixels.data()+y*kIesBakeWidth*4u,row_bytes);
            return BuildArtifact(decoded,setting,DXGI_FORMAT_R32G32B32A32_FLOAT,out);
        }
    }

    bool TextureImporter::DecodeRgba8(const WString &source_path, TextureArtifact &out_artifact)
    {
        out_artifact = {};
        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE) return false;
        struct ComScope
        {
            bool _initialized;
            ~ComScope() { if (_initialized) CoUninitialize(); }
        } com_scope{SUCCEEDED(com_result)};
        // These interfaces must die before com_scope; do not borrow DirectXTex's process-wide cached WIC factory.
        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf()))) ||
            FAILED(factory->CreateDecoderFromFilename(source_path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) ||
            FAILED(decoder->GetFrame(0u, frame.GetAddressOf())) || FAILED(factory->CreateFormatConverter(converter.GetAddressOf())))
            return false;
        UINT width = 0u, height = 0u;
        if (FAILED(frame->GetSize(&width, &height)) || width == 0u || height == 0u || width > std::numeric_limits<UINT>::max() / 4u)
            return false;
        const UINT stride = width * 4u;
        if (height > std::numeric_limits<UINT>::max() / stride ||
            FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            return false;
        // A format conversion alone does not apply the image's sRGB/gAMA color context.
        const UINT byte_count = stride * height;
        TextureArtifact decoded;
        decoded._pixel_data.resize(byte_count);
        if (FAILED(converter->CopyPixels(nullptr, stride, byte_count, decoded._pixel_data.data()))) return false;
        decoded._desc._width = width;
        decoded._desc._height = height;
        decoded._desc._format = EALGFormat::kALGFormatR8G8B8A8_UNORM;
        decoded._desc._is_linear = true;
        decoded._desc._is_readable = true;
        decoded._subresources.push_back({0u, byte_count});
        out_artifact = std::move(decoded);
        return true;
    }

    bool TextureImporter::DecodeExternal(const WString &source_path, const TextureImportSetting &setting, TextureArtifact &out_artifact)
    {
        CpuDiagnosticScope diagnostic_scope("texture.decode_external");
        PROFILE_BLOCK_CPU("texture.decode_external");
        out_artifact = {};
        const String extension = StringUtils::ToLowerAscii(ToChar(std::filesystem::path(source_path).extension().wstring()));
        if (extension == ".ies") return ImportIesArtifact(source_path,setting,out_artifact);
        if (setting._content == ETextureContent::kLightProfile) return false;
        if (extension != ".dds" && extension != ".hdr" && extension != ".exr" && extension != ".png" &&
            extension != ".jpg" && extension != ".jpeg" && extension != ".tga") return false;
        DirectX::ScratchImage decoded;
        const HRESULT decoded_result = LoadSourceImage(source_path, extension, decoded, true);
        if (FAILED(decoded_result) || !IsSingleTexture2D(decoded.GetMetadata()))
        {
            LOG_ERROR(L"External texture decode requires one valid 2D image: {} (HRESULT=0x{:08x})", source_path, static_cast<u32>(decoded_result));
            return false;
        }
        const auto source_meta = decoded.GetMetadata();
        // sRGB is a typed UNORM view choice. Floating-point HDR/data formats always remain linear.
        const DXGI_FORMAT format = setting._is_srgb ? DirectX::MakeSRGB(source_meta.format) : DirectX::MakeLinear(source_meta.format);
        if (ToAlgFormat(format) == EALGFormat::kALGFormatUNKOWN || !decoded.OverrideFormat(format)) return false;
        TextureImportSetting decoded_setting = setting;
        decoded_setting._is_srgb = DirectX::IsSRGB(format);
        DirectX::ScratchImage decompressed, mipmapped, compressed;
        const DirectX::ScratchImage *working = &decoded;
        const bool generate_mips = setting._generate_mipmap && source_meta.mipLevels == 1u && (source_meta.width > 1u || source_meta.height > 1u);
        if (generate_mips)
        {
            InitializeWicFactory();
            CpuDiagnosticScope mip_scope("texture.generate_mips");
            PROFILE_BLOCK_CPU("texture.generate_mips");
            const bool is_compressed = DirectX::IsCompressed(format);
            if (is_compressed)
            {
                CpuDiagnosticScope decompress_scope("texture.decompress");
                if (FAILED(DirectX::Decompress(decoded.GetImages(), decoded.GetImageCount(), decoded.GetMetadata(), DXGI_FORMAT_UNKNOWN, decompressed)))
                    return false;
                working = &decompressed;
            }
            CpuDiagnosticScope filter_scope("texture.filter_mips");
            const HRESULT mip_result = DirectX::GenerateMipMaps(working->GetImages(), working->GetImageCount(), working->GetMetadata(),
                                                               DirectX::TEX_FILTER_DEFAULT, 0u, mipmapped);
            filter_scope.Finish();
            if (FAILED(mip_result))
                return false;
            working = &mipmapped;
            if (is_compressed)
            {
                if (FAILED(DirectX::Compress(working->GetImages(), working->GetImageCount(), working->GetMetadata(), format,
                                             DirectX::TEX_COMPRESS_DEFAULT, DirectX::TEX_THRESHOLD_DEFAULT, compressed))) return false;
                // Newly generated mips may be compressed, but the authored base-level block bytes remain authoritative.
                const auto *source = decoded.GetImage(0u, 0u, 0u);
                const auto *destination = compressed.GetImage(0u, 0u, 0u);
                if (source == nullptr || destination == nullptr || source->slicePitch != destination->slicePitch) return false;
                std::memcpy(destination->pixels, source->pixels, source->slicePitch);
                working = &compressed;
            }
        }
        const bool built = BuildArtifact(*working, decoded_setting, format, out_artifact);
        if (built)
        {
            CpuDiagnosticCollector::Count("texture.decoded_pixels", source_meta.width * source_meta.height);
            CpuDiagnosticCollector::Count("texture.decoded_mips", out_artifact._subresources.size());
            CpuDiagnosticCollector::Count("texture.decoded_bytes", out_artifact._pixel_data.size());
        }
        return built;
    }

    bool TextureImporter::DecodeExternalPreview(const WString &source_path, const TextureImportSetting &setting, u32 max_dimension,
                                                TextureArtifact &out_artifact)
    {
        CpuDiagnosticScope diagnostic_scope("texture.decode_external_preview");
        PROFILE_BLOCK_CPU("texture.decode_external_preview");
        out_artifact = {};
        if (max_dimension == 0u || max_dimension > 16384u || source_path.empty() || source_path.find(L'\0') != WString::npos)
            return false;
        const String extension = StringUtils::ToLowerAscii(ToChar(std::filesystem::path(source_path).extension().wstring()));
        if (extension == ".ies") return ImportIesArtifact(source_path,setting,out_artifact);
        if (setting._content == ETextureContent::kLightProfile) return false;
        if (extension != ".dds" && extension != ".hdr" && extension != ".exr" && extension != ".png" &&
            extension != ".jpg" && extension != ".jpeg" && extension != ".tga")
            return false;
        DirectX::ScratchImage decoded;
        if (FAILED(LoadSourceImage(source_path, extension, decoded, true)) || !IsSingleTexture2D(decoded.GetMetadata()))
            return false;
        const auto source_meta = decoded.GetMetadata();
        const DXGI_FORMAT format = setting._is_srgb ? DirectX::MakeSRGB(source_meta.format) : DirectX::MakeLinear(source_meta.format);
        if (ToAlgFormat(format) == EALGFormat::kALGFormatUNKOWN || !decoded.OverrideFormat(format))
            return false;
        const auto *base = decoded.GetImage(0u, 0u, 0u);
        if (base == nullptr)
            return false;
        DirectX::ScratchImage decompressed;
        if (DirectX::IsCompressed(format))
        {
            CpuDiagnosticScope decompress_scope("texture.decompress");
            // Decompress only mip zero. Resize/GenerateMipMaps cannot filter BC blocks, and previews do not pay for BC recompression.
            if (FAILED(DirectX::Decompress(*base, DXGI_FORMAT_UNKNOWN, decompressed)))
                return false;
            base = decompressed.GetImage(0u, 0u, 0u);
            decoded.Release();
        }
        const size_t longest = std::max(source_meta.width, source_meta.height);
        const size_t width = longest <= max_dimension ? source_meta.width : std::max(size_t{1u}, source_meta.width * max_dimension / longest);
        const size_t height = longest <= max_dimension ? source_meta.height : std::max(size_t{1u}, source_meta.height * max_dimension / longest);
        DirectX::ScratchImage resized;
        // DirectXTex's non-WIC filtering honors typed sRGB during averaging; do not scale encoded color samples via a WIC scaler.
        // Non-WIC FANT aliases BOX, whose Resize implementation accepts only exact 2x reduction on both axes.
        // Triangle filtering supports arbitrary reductions and still averages linear-light sRGB samples.
        const auto resize_filter = static_cast<DirectX::TEX_FILTER_FLAGS>(((width * 2u == base->width && height * 2u == base->height)
            ? DirectX::TEX_FILTER_BOX : DirectX::TEX_FILTER_TRIANGLE) | DirectX::TEX_FILTER_FORCE_NON_WIC);
        CpuDiagnosticScope resize_scope("texture.preview_resize");
        // Integer RGBA8 footprints use an exact area kernel with a single final quantization.
        // Nonintegral reductions and other formats retain the existing DirectXTex filter.
        const bool integer_rgba8 = (base->format == DXGI_FORMAT_R8G8B8A8_UNORM || base->format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB)
            && base->width % width == 0u && base->height % height == 0u;
        const HRESULT resized_result = width == base->width && height == base->height
            ? resized.InitializeFromImage(*base) : integer_rgba8 ? ResizeIntegerRgba8(*base, width, height, resized)
                                                               : DirectX::Resize(*base, width, height, resize_filter, resized);
        resize_scope.Finish();
        if (FAILED(resized_result))
        {
            LOG_ERROR(L"External preview resize failed: {} ({}x{} -> {}x{}, HRESULT=0x{:08x})", source_path,
                      source_meta.width, source_meta.height, width, height, static_cast<u32>(resized_result));
            return false;
        }
        decoded.Release();
        decompressed.Release();
        DirectX::ScratchImage mipmapped;
        const DirectX::ScratchImage *working = &resized;
        if (setting._generate_mipmap && (width > 1u || height > 1u))
        {
            // Let DirectXTex select BOX for power-of-two inputs and LINEAR for other shapes; forcing BOX rejects NPOT mips.
            CpuDiagnosticScope mip_scope("texture.filter_mips");
            const HRESULT mip_result = DirectX::GenerateMipMaps(*resized.GetImage(0u, 0u, 0u), DirectX::TEX_FILTER_FORCE_NON_WIC, 0u, mipmapped);
            mip_scope.Finish();
            if (FAILED(mip_result))
            {
                LOG_ERROR(L"External preview mip generation failed: {} ({}x{}, HRESULT=0x{:08x})", source_path,
                          width, height, static_cast<u32>(mip_result));
                return false;
            }
            working = &mipmapped;
        }
        TextureImportSetting decoded_setting = setting;
        const auto preview_format = working->GetMetadata().format;
        decoded_setting._is_srgb = DirectX::IsSRGB(preview_format);
        const bool built = BuildArtifact(*working, decoded_setting, preview_format, out_artifact);
        if (built)
        {
            CpuDiagnosticCollector::Count("texture.preview_source_pixels", source_meta.width * source_meta.height);
            CpuDiagnosticCollector::Count("texture.preview_pixels", width * height);
            CpuDiagnosticCollector::Count("texture.preview_bytes", out_artifact._pixel_data.size());
        }
        return built;
    }

    bool TextureImporter::EstimateExternalDecodeMemory(const WString &source_path, const TextureImportSetting &setting, u32 max_dimension,
                                                       u64 &out_peak_bytes)
    {
        out_peak_bytes = 0u;
        (void) setting; // Include complete mip/artifact storage even when mip generation is disabled.
        if (max_dimension > 16384u || source_path.empty() || source_path.find(L'\0') != WString::npos)
            return false;
        std::error_code error_code;
        const auto file_bytes = std::filesystem::file_size(source_path, error_code);
        if (error_code)
            return false;
        const String extension = StringUtils::ToLowerAscii(ToChar(std::filesystem::path(source_path).extension().wstring()));
        if (extension == ".ies")
        {
            if (file_bytes == 0 || file_bytes > 64u*1024u*1024u) return false;
            out_peak_bytes=static_cast<u64>(file_bytes)*3u+32u*1024u*1024u;
            return true;
        }
        if (setting._content == ETextureContent::kLightProfile) return false;
        DirectX::TexMetadata metadata{};
        bool measured_exr_preview = false;
        HRESULT result = E_FAIL;
        if (extension == ".dds")
            result = DirectX::GetMetadataFromDDSFile(source_path.c_str(), DirectX::DDS_FLAGS_NONE, metadata);
        else if (extension == ".hdr")
            result = DirectX::GetMetadataFromHDRFile(source_path.c_str(), metadata);
        else if (extension == ".tga")
            result = DirectX::GetMetadataFromTGAFile(source_path.c_str(), metadata);
        else if (extension == ".exr")
        {
            try
            {
                std::ifstream source(std::filesystem::path(source_path), std::ios::binary);
                Imf::StdIFStream stream(source, "external EXR metadata");
                Imf::Header header;
                if (!ReadExrHeader(stream, header, metadata.width, metadata.height))
                    return false;
                bool half_channels = true;
                for (auto channel = header.channels().begin(); channel != header.channels().end(); ++channel)
                {
                    half_channels = half_channels && channel.channel().type == Imf::HALF;
                }
                // Only the measured scanline HALF ZIP/DWAA 1K/2K/4K -> 512 path uses the tighter workspace model.
                // Tiled, FLOAT/UINT, other codecs/shapes, other preview sizes and originals retain legacy headroom.
                measured_exr_preview = max_dimension == 512u && !header.hasTileDescription() && half_channels &&
                    (header.compression() == Imf::ZIP_COMPRESSION || header.compression() == Imf::DWAA_COMPRESSION) &&
                    metadata.width == metadata.height && (metadata.width == 1024u || metadata.width == 2048u || metadata.width == 4096u);
            }
            catch (const std::exception &)
            {
                return false;
            }
            metadata.depth = metadata.arraySize = metadata.mipLevels = 1u;
            metadata.dimension = DirectX::TEX_DIMENSION_TEXTURE2D;
            metadata.format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            result = S_OK;
        }
        else if (extension == ".png" || extension == ".jpg" || extension == ".jpeg")
        {
            const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE)
                return false;
            struct ComScope
            {
                bool _initialized;
                ~ComScope() { if (_initialized) CoUninitialize(); }
            } com_scope{SUCCEEDED(com_result)};
            Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
            Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
            Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
            UINT width = 0u, height = 0u;
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf()))) ||
                FAILED(factory->CreateDecoderFromFilename(source_path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) ||
                FAILED(decoder->GetFrame(0u, frame.GetAddressOf())) || FAILED(frame->GetSize(&width, &height)))
                return false;
            metadata.width = width;
            metadata.height = height;
            metadata.depth = metadata.arraySize = metadata.mipLevels = 1u;
            metadata.dimension = DirectX::TEX_DIMENSION_TEXTURE2D;
            metadata.format = DXGI_FORMAT_R8G8B8A8_UNORM;
            result = S_OK;
        }
        if (FAILED(result) || !IsSingleTexture2D(metadata) || ToAlgFormat(metadata.format) == EALGFormat::kALGFormatUNKOWN)
            return false;
        const u64 longest = std::max(metadata.width, metadata.height);
        const u64 width = max_dimension == 0u || longest <= max_dimension ? metadata.width : std::max(u64{1u}, metadata.width * max_dimension / longest);
        const u64 height = max_dimension == 0u || longest <= max_dimension ? metadata.height : std::max(u64{1u}, metadata.height * max_dimension / longest);
        if (measured_exr_preview)
        {
            // OpenEXR writes one RGBA32F source directly; filtering uses scanlines/small output buffers, not another full-source image.
            // 20 B/source pixel covers that 16 B image with 25% headroom. Output copies, codec/file allowance and first-use margin are separate.
            // Fresh-process 4K private high-water increments were 275-314 MiB; this reserves 372-377 MiB, not a hard process commit bound.
            const u64 pixel_budget = metadata.width * metadata.height * 20u + width * height * 64u + 32u * 1024u * 1024u;
            if (file_bytes > std::numeric_limits<u64>::max() - pixel_budget)
                return false;
            out_peak_bytes = pixel_budget + file_bytes;
            return true;
        }
        // Integer RGBA8 previews do not create the old full-source float filter image. Explicit source copies peak at 8 B/pixel;
        // allow 16 B/pixel, one file-sized codec allowance, 16 MiB fixed overhead and 64 B/output pixel for WIC/mips/packing.
        // Shed independent-process peaks inform the margin; WIC internals remain outside any proven hard commit bound.
        // Nonintegral filtering, non-WIC formats and originals retain the conservative legacy estimate.
        const bool integer_wic_preview = max_dimension != 0u && (extension == ".png" || extension == ".jpg" || extension == ".jpeg") &&
            metadata.width % width == 0u && metadata.height % height == 0u;
        if (integer_wic_preview)
        {
            const u64 pixel_budget = metadata.width * metadata.height * 16u + width * height * 64u + 16u * 1024u * 1024u;
            if (file_bytes > std::numeric_limits<u64>::max() - pixel_budget)
                return false;
            out_peak_bytes = pixel_budget + file_bytes;
            return true;
        }
        // DDS budgets float decompression conservatively. Full output is already included in the source weight.
        const u64 source_weight = extension == ".exr" || extension == ".hdr" || extension == ".dds" ? 64u : 32u;
        const u64 pixel_budget = metadata.width * metadata.height * source_weight + (max_dimension == 0u ? 0u : width * height * 64u);
        if (file_bytes > (std::numeric_limits<u64>::max() - pixel_budget) / 2u)
            return false;
        out_peak_bytes = pixel_budget + file_bytes * 2u;
        if (max_dimension != 0u)
            out_peak_bytes = std::max(out_peak_bytes, u64{128u * 1024u});
        return true;
    }

    bool TextureImporter::Import(const WString &source_path, const TextureImportSetting &setting, TextureArtifact &out_artifact)
    {
        out_artifact = {};
        const HRESULT com_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE)
            return false;
        struct ComScope
        {
            bool _initialized;
            ~ComScope()
            {
                if (_initialized)
                    CoUninitialize();
            }
        } com_scope{SUCCEEDED(com_result)};
        // DirectXTex's factory has a fast raw-pointer lookup; publish its one-time initialization
        // through this gate before concurrent worker decoders enter the existing WIC path.
        InitializeWicFactory();
        const String extension = su::ToLower(ToChar(std::filesystem::path(source_path).extension().wstring()));
        if (extension == ".ies") return ImportIesArtifact(source_path,setting,out_artifact);
        if (setting._content == ETextureContent::kLightProfile) return false;
        DirectX::ScratchImage decoded;
        const HRESULT load_result = LoadSourceImage(source_path, extension, decoded);
        if (FAILED(load_result))
        {
            LOG_ERROR(L"Texture import failed at decode: {} (extension={}, HRESULT=0x{:08x})", source_path, ToWChar(extension.c_str()),
                      static_cast<u32>(load_result));
            return false;
        }
        const DXGI_FORMAT target_format = ResolveFormat(setting);
        if (target_format == DXGI_FORMAT_UNKNOWN)
        {
            LOG_ERROR(L"Texture import failed at format resolution: {} (compression={}, content={})", source_path,
                      static_cast<u32>(setting._compression), static_cast<u32>(setting._content));
            return false;
        }
        const auto source_meta = decoded.GetMetadata();
        const size_t max_size = static_cast<size_t>(setting._max_size);
        if (extension == ".dds" && source_meta.format == target_format &&
            source_meta.width <= max_size && source_meta.height <= max_size &&
            (!setting._generate_mipmap || source_meta.mipLevels > 1u))
        {
            if (BuildArtifact(decoded, setting, target_format, out_artifact))
                return true;
            LOG_ERROR(L"Texture import failed at artifact build: {} (format={})", source_path,
                      static_cast<u32>(source_meta.format));
            return false;
        }
        DirectX::ScratchImage normalized;
        const DXGI_FORMAT normalized_format = setting._content == ETextureContent::kHdr
            ? DXGI_FORMAT_R32G32B32A32_FLOAT
            : DXGI_FORMAT_R8G8B8A8_UNORM;
        const DirectX::ScratchImage *normalized_image = &decoded;
        if (source_meta.format != normalized_format)
        {
            const HRESULT convert_result = DirectX::Convert(decoded.GetImages(), decoded.GetImageCount(), source_meta,
                                                            normalized_format, DirectX::TEX_FILTER_DEFAULT,
                                                            DirectX::TEX_THRESHOLD_DEFAULT, normalized);
            if (FAILED(convert_result))
            {
                LOG_ERROR(L"Texture import failed at conversion: {} (source_format={}, target_format={}, "
                          L"HRESULT=0x{:08x})", source_path, static_cast<u32>(source_meta.format),
                          static_cast<u32>(normalized_format), static_cast<u32>(convert_result));
                return false;
            }
            normalized_image = &normalized;
        }
        size_t target_width = normalized_image->GetMetadata().width;
        size_t target_height = normalized_image->GetMetadata().height;
        if (max_size < target_width || max_size < target_height)
        {
            const float scale = std::min(1.0f, std::min(static_cast<float>(max_size) / target_width,
                                                        static_cast<float>(max_size) / target_height));
            target_width = static_cast<size_t>(std::max(1.0f, target_width * scale));
            target_height = static_cast<size_t>(std::max(1.0f, target_height * scale));
        }
        const bool is_bc = DirectX::IsCompressed(target_format);
        if (is_bc) { target_width = (target_width + 3u) & ~size_t(3u); target_height = (target_height + 3u) & ~size_t(3u); }
        DirectX::ScratchImage resized;
        const DirectX::ScratchImage *working = normalized_image;
        if (target_width != normalized_image->GetMetadata().width ||
            target_height != normalized_image->GetMetadata().height)
        {
            const HRESULT resize_result = DirectX::Resize(normalized_image->GetImages(),
                                                          normalized_image->GetImageCount(), normalized_image->GetMetadata(),
                                                          target_width, target_height, DirectX::TEX_FILTER_DEFAULT, resized);
            if (FAILED(resize_result))
            {
                LOG_ERROR(L"Texture import failed at resize: {} (width={}, height={}, HRESULT=0x{:08x})", source_path,
                          target_width, target_height, static_cast<u32>(resize_result));
                return false;
            }
            working = &resized;
        }
        bool has_alpha_transparency = false;
        bool is_cutout_alpha = false;
        if (setting._content == ETextureContent::kColor && working->GetMetadata().format == DXGI_FORMAT_R8G8B8A8_UNORM)
        {
            if (const auto *base_image = working->GetImage(0u, 0u, 0u))
            {
                has_alpha_transparency = AnalyzeAlphaRgba8(*base_image, is_cutout_alpha);
                if (has_alpha_transparency)
                {
                    DilateTransparentRgbRgba8(*base_image, is_cutout_alpha);
                }
            }
        }
        DirectX::ScratchImage mipmapped;
        if (setting._generate_mipmap)
        {
            HRESULT mipmap_result = E_FAIL;
            if (has_alpha_transparency)
            {
                if (const auto *base_image = working->GetImage(0u, 0u, 0u))
                {
                    mipmap_result = GenerateColorMipMapsRgba8(*base_image, setting._is_srgb, is_cutout_alpha, mipmapped);
                }
            }
            else
            {
                mipmap_result = DirectX::GenerateMipMaps(working->GetImages(), working->GetImageCount(),
                                                         working->GetMetadata(), DirectX::TEX_FILTER_DEFAULT,
                                                         0u, mipmapped);
            }
            if (FAILED(mipmap_result))
            {
                LOG_ERROR(L"Texture import failed at mipmap generation: {} (HRESULT=0x{:08x})", source_path,
                          static_cast<u32>(mipmap_result));
                return false;
            }
            working = &mipmapped;
        }
        DirectX::ScratchImage compressed;
        if (is_bc)
        {
            auto flags = DirectX::TEX_COMPRESS_PARALLEL;
            if (setting._is_srgb && DirectX::IsSRGB(target_format))
                flags |= DirectX::TEX_COMPRESS_SRGB_IN;
            if (setting._compression_quality == ETextureCompressionQuality::kFast || setting._compression_quality == ETextureCompressionQuality::kNormal)
                flags |= DirectX::TEX_COMPRESS_BC7_QUICK;
            if (setting._compression_quality == ETextureCompressionQuality::kHigh)
                flags |= DirectX::TEX_COMPRESS_BC7_USE_3SUBSETS;
            const HRESULT compress_result = DirectX::Compress(working->GetImages(), working->GetImageCount(),
                                                               working->GetMetadata(), target_format, flags,
                                                               DirectX::TEX_THRESHOLD_DEFAULT, compressed);
            if (FAILED(compress_result))
            {
                LOG_ERROR(L"Texture import failed at compression: {} (target_format={}, HRESULT=0x{:08x})", source_path,
                          static_cast<u32>(target_format), static_cast<u32>(compress_result));
                return false;
            }
            working = &compressed;
        }
        if (BuildArtifact(*working, setting, target_format, out_artifact))
            return true;
        LOG_ERROR(L"Texture import failed at artifact build: {} (format={})", source_path,
                  static_cast<u32>(working->GetMetadata().format));
        return false;
    }
}
