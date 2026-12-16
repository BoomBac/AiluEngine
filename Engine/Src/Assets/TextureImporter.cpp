#include "Framework/Common/Log.h"
#include "Framework/Common/StringUtils.h"
#include "Framework/Common/StringConversion.h"
#include "Framework/Common/Profiler.h"
#include "Assets/TextureImporter.h"
#include "pch.h"
#include <DirectXTex.h>
#include "Render/LegacyFormat.h"
#define TINYEXR_IMPLEMENTATION
#include "Ext/tinyexr.h"
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace Ailu
{
    namespace
    {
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

        HRESULT LoadExr(const WString &source_path, DirectX::ScratchImage &decoded)
        {
            float *pixels = nullptr;
            int width = 0, height = 0;
            const char *error = nullptr;
            const auto path = ToChar(source_path);
            if (LoadEXR(&pixels, &width, &height, path.c_str(), &error) != TINYEXR_SUCCESS)
            {
                LOG_ERROR("EXR decode failed: {}", error != nullptr ? error : "unknown error");
                if (error != nullptr)
                    FreeEXRErrorMessage(error);
                std::free(pixels);
                return E_FAIL;
            }
            const HRESULT result = decoded.Initialize2D(DXGI_FORMAT_R32G32B32A32_FLOAT, width, height, 1, 1);
            if (SUCCEEDED(result))
            {
                const auto *image = decoded.GetImage(0, 0, 0);
                const size_t row_size = static_cast<size_t>(width) * sizeof(float) * 4;
                for (int row = 0; row < height; ++row)
                    std::memcpy(image->pixels + row * image->rowPitch, pixels + row * width * 4, row_size);
            }
            std::free(pixels);
            return result;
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
            if (!raw_ldr) return DirectX::LoadFromWICFile(source_path.c_str(), DirectX::WIC_FLAGS_FORCE_RGB, nullptr, decoded);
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
        const HRESULT resized_result = width == base->width && height == base->height
            ? resized.InitializeFromImage(*base) : DirectX::Resize(*base, width, height, resize_filter, resized);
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
        DirectX::TexMetadata metadata{};
        HRESULT result = E_FAIL;
        if (extension == ".dds")
            result = DirectX::GetMetadataFromDDSFile(source_path.c_str(), DirectX::DDS_FLAGS_NONE, metadata);
        else if (extension == ".hdr")
            result = DirectX::GetMetadataFromHDRFile(source_path.c_str(), metadata);
        else if (extension == ".tga")
            result = DirectX::GetMetadataFromTGAFile(source_path.c_str(), metadata);
        else if (extension == ".exr")
        {
            const auto path = ToChar(source_path);
            EXRVersion version{};
            if (ParseEXRVersionFromFile(&version, path.c_str()) != TINYEXR_SUCCESS || version.multipart || version.non_image)
                return false;
            EXRHeader header;
            InitEXRHeader(&header);
            const char *error = nullptr;
            const int parsed = ParseEXRHeaderFromFile(&header, &version, path.c_str(), &error);
            const i64 width = static_cast<i64>(header.data_window.max_x) - header.data_window.min_x + 1;
            const i64 height = static_cast<i64>(header.data_window.max_y) - header.data_window.min_y + 1;
            const bool valid = parsed == TINYEXR_SUCCESS && header.num_channels > 0 && header.num_channels <= 4 &&
                               width > 0 && height > 0 && width <= 16384 && height <= 16384;
            FreeEXRHeader(&header);
            if (error != nullptr)
                FreeEXRErrorMessage(error);
            if (!valid)
                return false;
            metadata.width = static_cast<size_t>(width);
            metadata.height = static_cast<size_t>(height);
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
        // Known-pipeline estimate including mip/artifact copies: byte images 32 B/source pixel, float/EXR/DDS 64 B/source pixel.
        // DDS budgets float decompression conservatively. Preview output gets extra bounded filter/mip/copy headroom;
        // full output is already included in the source weight. Codec internals are not a hard process-commit bound.
        const u64 source_weight = extension == ".exr" || extension == ".hdr" || extension == ".dds" ? 64u : 32u;
        const u64 pixel_budget = metadata.width * metadata.height * source_weight + (max_dimension == 0u ? 0u : width * height * 64u);
        if (file_bytes > (std::numeric_limits<u64>::max() - pixel_budget) / 2u)
            return false;
        out_peak_bytes = pixel_budget + file_bytes * 2u;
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
        DirectX::ScratchImage mipmapped;
        if (setting._generate_mipmap)
        {
            const HRESULT mipmap_result = DirectX::GenerateMipMaps(working->GetImages(), working->GetImageCount(),
                                                                    working->GetMetadata(), DirectX::TEX_FILTER_DEFAULT,
                                                                    0u, mipmapped);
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
