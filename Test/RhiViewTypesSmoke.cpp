#include "RHI/Types/BufferView.h"
#include "RHI/Types/TextureView.h"
#include <array>
#include <iostream>
#include <limits>
#include <unordered_map>

#if defined(__dxgiformat_h__) || defined(__d3d12_h__) || defined(_WINDOWS_)
#error Public RHI view headers must not import Windows graphics headers.
#endif

namespace
{
    using namespace Ailu::RHI;
    unsigned s_checks = 0, s_failures = 0;
    void Check(bool condition, const char *name)
    {
        ++s_checks;
        if (!condition) { ++s_failures; std::cerr << "FAIL " << name << '\n'; }
    }

    void TextureRanges()
    {
        TextureDesc resource;
        resource._extent = {16, 8, 1};
        resource._mip_levels = 5;
        resource._array_layers = 4;
        resource._usage = ETextureUsage::kSampled | ETextureUsage::kStorage | ETextureUsage::kColorAttachment;
        auto view = DefaultTextureViewDesc(resource);
        Check(view._dimension == ETextureViewDimension::k2DArray && view._range._mip_count == 5 && view._range._layer_count == 4,
              "VIEW-01/02 default is an explicit complete mip/layer range");
        Check(!ValidateTextureViewDesc(view, resource), "VIEW-01 complete view valid");
        for (unsigned mip = 0; mip < 5; ++mip)
            for (unsigned layer = 0; layer < 4; ++layer)
            {
                auto single = view;
                single._range = {EFormatAspect::kColor, mip, 1, layer, 1};
                Check(!ValidateTextureViewDesc(single, resource), "VIEW-01/02 each valid mip/layer");
                single._range._mip_count = 5 - mip;
                single._range._layer_count = 4 - layer;
                Check(!ValidateTextureViewDesc(single, resource), "VIEW-01/02 suffix range");
                ++single._range._mip_count;
                Check(ValidateTextureViewDesc(single, resource), "VIEW-01 suffix crossing last mip rejects");
            }
        for (const auto invalid : {0u, 6u, UINT32_MAX})
        {
            auto bad = view;
            bad._range._mip_count = invalid;
            Check(ValidateTextureViewDesc(bad, resource), "VIEW-01 zero/oversized/sentinel mip count rejects");
            bad = view;
            bad._range._layer_count = invalid;
            Check(ValidateTextureViewDesc(bad, resource), "VIEW-02 zero/oversized/sentinel layer count rejects");
        }
        view._range._base_mip = UINT32_MAX;
        Check(ValidateTextureViewDesc(view, resource), "VIEW-01 overflowing mip start rejects");
        view = DefaultTextureViewDesc(resource, EViewType::kStorage);
        Check(view._range._mip_count == 1 && !ValidateTextureViewDesc(view, resource), "VIEW-01 writable default selects exactly mip zero");
        view._range._mip_count = 2;
        Check(ValidateTextureViewDesc(view, resource), "VIEW-01 writable multi-mip rejects");
        view = DefaultTextureViewDesc(resource, EViewType::kColorAttachment);
        Check(!ValidateTextureViewDesc(view, resource), "VIEW-02 array color attachment valid");
        resource._usage = ETextureUsage::kSampled;
        Check(ValidateTextureViewDesc(view, resource), "VIEW-02 missing attachment usage rejects");
        view = DefaultTextureViewDesc(resource);
        view._type = static_cast<EViewType>(255);
        Check(ValidateTextureViewDesc(view, resource), "VIEW-01 unknown view type rejects");
        view = DefaultTextureViewDesc(resource);
        view._dimension = static_cast<ETextureViewDimension>(255);
        Check(ValidateTextureViewDesc(view, resource), "VIEW-01 unknown dimension rejects");
    }

    void CubeAndVolume()
    {
        TextureDesc resource;
        resource._extent = {16, 16, 1};
        resource._array_layers = 18;
        resource._mip_levels = 5;
        resource._cube_compatible = true;
        auto view = DefaultTextureViewDesc(resource);
        Check(view._dimension == ETextureViewDimension::kCubeArray && view._range._layer_count == 18 && !ValidateTextureViewDesc(view, resource),
              "VIEW-02 cube array default covers three cubes");
        view._range._base_layer = 6;
        view._range._layer_count = 12;
        Check(!ValidateTextureViewDesc(view, resource), "VIEW-02 cube array suffix");
        view._range._base_layer = 1;
        Check(ValidateTextureViewDesc(view, resource), "VIEW-02 cube face start must align six");
        view._range._base_layer = 6;
        view._range._layer_count = 7;
        Check(ValidateTextureViewDesc(view, resource), "VIEW-02 partial cube rejects");
        view = DefaultTextureViewDesc(resource);
        view._dimension = ETextureViewDimension::k2DArray;
        Check(!ValidateTextureViewDesc(view, resource), "VIEW-02 cube resource may expose faces as a 2D array");
        resource._cube_compatible = false;
        view._dimension = ETextureViewDimension::kCubeArray;
        Check(ValidateTextureViewDesc(view, resource), "VIEW-02 non-cube creation cannot become cube view");

        resource = {};
        resource._dimension = ETextureDimension::k3D;
        resource._extent = {16, 8, 8};
        resource._mip_levels = 5;
        resource._usage = ETextureUsage::kSampled | ETextureUsage::kStorage | ETextureUsage::kColorAttachment;
        view = DefaultTextureViewDesc(resource);
        Check(view._dimension == ETextureViewDimension::k3D && view._range._layer_count == 1 && !ValidateTextureViewDesc(view, resource),
              "VIEW-04 3D sampled depth is not array layers");
        for (const auto type : {EViewType::kStorage, EViewType::kColorAttachment})
            for (unsigned mip = 0; mip < 5; ++mip)
            {
                view = DefaultTextureViewDesc(resource, type);
                view._range._base_mip = mip;
                const auto depth = std::max(1u, 8u >> mip);
                view._first_w_slice = depth - 1;
                view._w_slice_count = 1;
                Check(!ValidateTextureViewDesc(view, resource), "VIEW-04 last W slice at each mip");
                ++view._w_slice_count;
                Check(ValidateTextureViewDesc(view, resource), "VIEW-04 W slice beyond mip depth rejects");
                view._first_w_slice = UINT32_MAX;
                Check(ValidateTextureViewDesc(view, resource), "VIEW-04 W slice addition cannot overflow");
            }
        view = DefaultTextureViewDesc(resource);
        view._range._base_layer = 1;
        Check(ValidateTextureViewDesc(view, resource), "VIEW-04 W-slice cannot masquerade as layer");
    }

    void AspectsAndFormats()
    {
        for (const auto format : {EPixelFormat::kD16Unorm, EPixelFormat::kD24UnormS8Uint, EPixelFormat::kD32Float, EPixelFormat::kD32FloatS8Uint})
        {
            TextureDesc resource;
            resource._format = format;
            resource._usage = ETextureUsage::kSampled | ETextureUsage::kDepthStencilAttachment;
            auto view = DefaultTextureViewDesc(resource);
            Check(view._range._aspect == EFormatAspect::kDepth && !ValidateTextureViewDesc(view, resource), "VIEW-03 depth SRV logical format preserved");
            view._range._aspect = EFormatAspect::kStencil;
            const bool stencil = HasAnyFlags(GetFormatInfo(format)._aspects, EFormatAspect::kStencil);
            Check((ValidateTextureViewDesc(view, resource) == nullptr) == stencil, "VIEW-03 stencil only supported when present");
            view = DefaultTextureViewDesc(resource, EViewType::kDepthStencil);
            Check(!ValidateTextureViewDesc(view, resource), "VIEW-03 DSV owns complete native aspects");
            if (stencil)
            {
                view._range._aspect = EFormatAspect::kDepth;
                Check(ValidateTextureViewDesc(view, resource), "VIEW-03 partial depth/stencil DSV rejects");
                view = DefaultTextureViewDesc(resource);
                view._range._aspect = EFormatAspect::kDepth | EFormatAspect::kStencil;
                Check(ValidateTextureViewDesc(view, resource), "VIEW-03 combined plane sampled view rejects");
            }
        }
        for (const auto linear : {EPixelFormat::kRGBA8Unorm, EPixelFormat::kBGRA8Unorm, EPixelFormat::kBC1Unorm, EPixelFormat::kBC7Unorm})
        {
            TextureDesc resource;
            resource._format = linear;
            resource._extent = {8, 8, 1};
            auto view = DefaultTextureViewDesc(resource);
            view._format = GetFormatInfo(linear)._srgb_pair;
            Check(ValidateTextureViewDesc(view, resource), "VIEW-06 linear/sRGB reinterpretation requires permission");
            resource._allow_view_reinterpretation = true;
            Check(!ValidateTextureViewDesc(view, resource), "VIEW-06 explicit pair permission enables sampled alternate format");
            view._format = EPixelFormat::kRGBA8Uint;
            Check(ValidateTextureViewDesc(view, resource), "VIEW-06 same byte count does not authorize integer reinterpretation");
        }
        TextureDesc resource;
        resource._sample_count = 4;
        resource._usage = ETextureUsage::kSampled | ETextureUsage::kColorAttachment;
        auto view = DefaultTextureViewDesc(resource);
        Check(view._dimension == ETextureViewDimension::k2DMultisample && !ValidateTextureViewDesc(view, resource), "VIEW-05 MSAA default dimension");
        view._dimension = ETextureViewDimension::k2D;
        Check(ValidateTextureViewDesc(view, resource), "VIEW-05 non-MSAA dimension rejects MSAA resource");
        resource._sample_count = 1;
        view._dimension = ETextureViewDimension::k2DMultisample;
        Check(ValidateTextureViewDesc(view, resource), "VIEW-05 MSAA dimension rejects single sample resource");
        resource = {};
        view = DefaultTextureViewDesc(resource);
        FormatCapabilities caps{};
        Check(ValidateTextureViewDesc(view, resource, caps), "VIEW-01 capability absence rejects sampled view");
        caps._sampled = true;
        caps._texture_2d = true;
        caps._msaa_sample_counts = 1;
        Check(!ValidateTextureViewDesc(view, resource, caps), "VIEW-01 exact queried capability permits sampled view");
    }

    void BufferRanges()
    {
        BufferDesc resource{256, EBufferUsage::kShaderResource | EBufferUsage::kStorage, EMemoryUsage::kGpuOnly};
        for (const auto type : {EBufferViewType::kShaderResource, EBufferViewType::kStorage})
            for (const auto mode : {EBufferViewMode::kRaw, EBufferViewMode::kStructured, EBufferViewMode::kTyped})
            {
                auto view = DefaultBufferViewDesc(resource, type, mode);
                if (mode == EBufferViewMode::kStructured) view._stride = 16;
                if (mode == EBufferViewMode::kTyped) view._format = EPixelFormat::kRGBA32Uint;
                Check(!ValidateBufferViewDesc(view, resource), "VIEW-07 whole raw/structured/typed range");
                view._offset = 32;
                view._size = 64;
                Check(!ValidateBufferViewDesc(view, resource), "VIEW-07 explicit aligned subrange");
                view._offset = 1;
                Check(ValidateBufferViewDesc(view, resource), "VIEW-07 misaligned element start rejects");
                view._offset = 32;
                view._size = 63;
                Check(ValidateBufferViewDesc(view, resource), "VIEW-07 incomplete element rejects");
                view._offset = UINT64_MAX - 3;
                view._size = 16;
                Check(ValidateBufferViewDesc(view, resource), "VIEW-07 overflowing range rejects");
            }
        auto view = DefaultBufferViewDesc(resource);
        view._size = 0;
        Check(ValidateBufferViewDesc(view, resource), "VIEW-07 no implicit zero-sized default view");
        view = DefaultBufferViewDesc(resource);
        view._stride = 4;
        Check(ValidateBufferViewDesc(view, resource), "VIEW-07 raw stride cannot be silently ignored");
        view = DefaultBufferViewDesc(resource, EBufferViewType::kShaderResource, EBufferViewMode::kStructured);
        for (const auto stride : {0u, 1u, 6u, UINT32_MAX})
        {
            view._stride = stride;
            Check(ValidateBufferViewDesc(view, resource), "VIEW-07 zero/non-four-byte/overflowing structured stride rejects");
        }
        view._stride = 16;
        BufferViewLimits limits;
        limits._max_structured_stride = 12;
        Check(ValidateBufferViewDesc(view, resource, limits), "VIEW-07 actual stride capability enforced");
        view = DefaultBufferViewDesc(resource, EBufferViewType::kShaderResource, EBufferViewMode::kTyped);
        for (const auto format : {EPixelFormat::kUnknown, EPixelFormat::kBC1Unorm, EPixelFormat::kD32Float, EPixelFormat::kRGBA8UnormSrgb})
        {
            view._format = format;
            Check(ValidateBufferViewDesc(view, resource), "VIEW-07 typed buffer forbids absent/compressed/depth/sRGB format");
        }
        resource._usage = EBufferUsage::kCopySource;
        view = DefaultBufferViewDesc(resource);
        Check(ValidateBufferViewDesc(view, resource), "VIEW-07 resource usage gates view interpretation");
    }

    void ConstantsAndCounters()
    {
        BufferViewLimits limits;
        limits._uniform_alignment = 256;
        limits._max_uniform_size = 65536;
        limits._counter_alignment = 4096;
        BufferDesc resource{513, EBufferUsage::kUniform, EMemoryUsage::kCpuUpload};
        auto view = DefaultBufferViewDesc(resource, EBufferViewType::kConstant);
        Check(!ValidateBufferViewDesc(view, resource, limits), "VIEW-08 full logical CBV tail may use physical allocation padding");
        view._offset = 256;
        view._size = 257;
        Check(!ValidateBufferViewDesc(view, resource, limits), "VIEW-08 aligned CBV offset and logical tail");
        view._size = 256;
        Check(!ValidateBufferViewDesc(view, resource, limits), "VIEW-08 interior aligned CBV range");
        view._size = 255;
        Check(ValidateBufferViewDesc(view, resource, limits), "VIEW-08 interior unaligned CBV size rejects");
        view._size = 257;
        view._offset = 1;
        Check(ValidateBufferViewDesc(view, resource, limits), "VIEW-08 unaligned CBV offset rejects");
        resource._size = 65537;
        view = DefaultBufferViewDesc(resource, EBufferViewType::kConstant);
        Check(ValidateBufferViewDesc(view, resource, limits), "VIEW-08 CBV exceeds backend 64KiB limit");

        resource = {256, EBufferUsage::kStorage, EMemoryUsage::kGpuOnly};
        BufferDesc counter{8192, EBufferUsage::kStorage, EMemoryUsage::kGpuOnly};
        view = DefaultBufferViewDesc(resource, EBufferViewType::kStorage, EBufferViewMode::kStructured);
        view._stride = 16;
        view._counter = {4, 7, 4096};
        Check(!ValidateBufferViewDesc(view, resource, limits, &counter), "VIEW-08 explicit independent counter binding");
        Check(ValidateBufferViewDesc(view, resource, limits), "VIEW-08 counter identity requires actual matching resource");
        view._counter._offset = 4;
        Check(ValidateBufferViewDesc(view, resource, limits, &counter), "VIEW-08 native counter alignment enforced");
        view._counter._offset = 8192;
        Check(ValidateBufferViewDesc(view, resource, limits, &counter), "VIEW-08 counter word must be inside range");
        view._counter._offset = 0;
        view._mode = EBufferViewMode::kRaw;
        view._stride = 0;
        Check(ValidateBufferViewDesc(view, resource, limits, &counter), "VIEW-08 counter cannot attach to raw UAV");
        view._mode = EBufferViewMode::kStructured;
        view._stride = 16;
        counter._memory = EMemoryUsage::kCpuUpload;
        Check(ValidateBufferViewDesc(view, resource, limits, &counter), "VIEW-08 counter cannot use CPU upload memory");
        view._counter = {};
        view._counter._resource_generation = 1;
        Check(ValidateBufferViewDesc(view, resource, limits), "VIEW-08 absent counter cannot retain stale generation");
    }

    void CanonicalIdentity()
    {
        struct TextureConstantHash { std::size_t operator()(const TextureViewDesc &) const { return 0; } };
        struct TextureEqual { bool operator()(const TextureViewDesc &a, const TextureViewDesc &b) const { return CanonicalTextureViewEqual(a, b); } };
        std::unordered_map<TextureViewDesc, unsigned, TextureConstantHash, TextureEqual> textures;
        TextureDesc resource;
        resource._extent = {16, 16, 1};
        resource._mip_levels = 5;
        auto view = DefaultTextureViewDesc(resource);
        for (unsigned mip = 0; mip < 5; ++mip)
        {
            auto item = view;
            item._range._base_mip = mip;
            item._range._mip_count = 1;
            textures.emplace(item, mip + 1);
            Check(textures.at(item) == mip + 1, "VIEW-10 complete descriptor equality resolves forced hash collision");
            Check(CanonicalTextureViewHash(item) == CanonicalTextureViewHash(NormalizeTextureViewDesc(item, resource)),
                  "VIEW-09 normalization preserves active range identity");
        }
        Check(textures.size() == 5, "VIEW-10 five colliding mips remain five cache entries");
        auto inactive = view;
        inactive._first_w_slice = 43;
        inactive._w_slice_count = 99;
        inactive = NormalizeTextureViewDesc(inactive, resource);
        Check(CanonicalTextureViewEqual(inactive, view) && CanonicalTextureViewHash(inactive) == CanonicalTextureViewHash(view),
              "VIEW-09 inactive W fields canonicalize to one sampled identity");

        struct BufferConstantHash { std::size_t operator()(const BufferViewDesc &) const { return 0; } };
        struct BufferEqual { bool operator()(const BufferViewDesc &a, const BufferViewDesc &b) const { return CanonicalBufferViewEqual(a, b); } };
        std::unordered_map<BufferViewDesc, unsigned, BufferConstantHash, BufferEqual> buffers;
        BufferDesc buffer{256, EBufferUsage::kShaderResource, EMemoryUsage::kGpuOnly};
        auto bv = DefaultBufferViewDesc(buffer);
        for (unsigned offset = 0; offset < 64; offset += 4)
        {
            bv._offset = offset;
            bv._size = 4;
            buffers.emplace(bv, offset);
            Check(buffers.at(bv) == offset, "VIEW-10 colliding buffer byte ranges retain complete equality");
            Check(CanonicalBufferViewHash(bv) == CanonicalBufferViewHash(NormalizeBufferViewDesc(bv)), "VIEW-09 buffer normalized hash stable");
        }
        Check(buffers.size() == 16, "VIEW-10 sixteen colliding buffer ranges distinct");
        auto changed = bv;
        changed._counter = {4, 7, 0};
        Check(!CanonicalBufferViewEqual(changed, bv), "VIEW-10 counter resource identity participates in equality");
        changed = bv;
        changed._counter._resource_generation = 8;
        Check(!CanonicalBufferViewEqual(changed, bv), "VIEW-11 counter generation participates in equality");
        ViewHandle handle;
        Check(!handle.IsValid(), "VIEW-11 empty view handle invalid");
        handle = {1, 4, 7, 9, 0};
        Check(handle.IsValid(), "VIEW-11 explicit device/resource/generation/native-version/view identity valid");
        auto replacement = handle;
        ++replacement._resource_generation;
        Check(replacement != handle, "VIEW-11 resource generation distinguishes recycled registry slot");
        replacement = handle;
        ++replacement._resource_version;
        Check(replacement != handle, "VIEW-11 wrapper recreation distinguishes native version");
        replacement = handle;
        ++replacement._device_id;
        Check(replacement != handle, "VIEW-11 device identity distinguishes otherwise identical resource handles");
        replacement = handle;
        ++replacement._view_generation;
        Check(replacement != handle, "VIEW-11 descriptor slot refresh changes handle identity without cache growth");
    }
}

int main()
{
    TextureRanges();
    CubeAndVolume();
    AspectsAndFormats();
    BufferRanges();
    ConstantsAndCounters();
    CanonicalIdentity();
    std::cout << (s_failures ? "FAIL" : "PASS") << " checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures ? 1 : 0;
}
