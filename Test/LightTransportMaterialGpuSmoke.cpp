#include "Render/LightTransport/CpuTextureSnapshot.h"
#include "Res/Shaders/hlsl/light_transport/material_eval.hlsli"

#include <Windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
namespace LT = Ailu::Render::LightTransport;

namespace
{
    using Color = std::array<float, 4>;
    constexpr unsigned kOutputCapacity = 1024u;
    constexpr unsigned kRecordsPerQuery = 6u;
    constexpr float kSampleTolerance = 0.002f;

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void CheckHr(HRESULT result)
    {
        if (FAILED(result)) throw std::runtime_error("HRESULT=" + std::to_string(static_cast<unsigned>(result)));
    }

    std::vector<unsigned char> ReadFile(const fs::path &path)
    {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        Require(file.good(), "compiled material probe DXIL is missing");
        const auto size = file.tellg();
        Require(size > 0, "material probe DXIL is empty");
        std::vector<unsigned char> result(static_cast<size_t>(size));
        file.seekg(0);
        file.read(reinterpret_cast<char *>(result.data()), static_cast<std::streamsize>(result.size()));
        Require(file.good(), "failed to read material probe DXIL");
        return result;
    }

    struct TextureFixture
    {
        unsigned _width = 4u;
        unsigned _mips = 3u;
        DXGI_FORMAT _format = DXGI_FORMAT_R32G32B32A32_FLOAT;

        bool IsByte() const { return _format != DXGI_FORMAT_R32G32B32A32_FLOAT; }
        bool IsSrgb() const { return _format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; }

        std::array<unsigned char, 4> Bytes(unsigned mip, int x, int y) const
        {
            if (mip == 0u && x == 0 && y == 0) return {1u, 10u, 11u, 128u};
            return {static_cast<unsigned char>(24 + mip * 40 + x * 20 + y * 12),
                    static_cast<unsigned char>(48 + mip * 32 + x * 12 + y * 16),
                    static_cast<unsigned char>(224 - mip * 24 - x * 16 - y * 8),
                    static_cast<unsigned char>(48 + mip * 24 + x * 20 + y * 12)};
        }

        Color Texel(unsigned mip, int x, int y) const
        {
            if (!IsByte()) return {0.125f + 0.25f * mip + 0.0625f * x + 0.03125f * y,
                                   0.25f + 0.125f * mip + 0.03125f * x,
                                   0.875f - 0.125f * mip - 0.0625f * y, 0.25f + 0.0625f * x + 0.03125f * y};
            const auto bytes = Bytes(mip, x, y);
            Color result{};
            for (unsigned channel = 0u; channel < 4u; ++channel)
            {
                const float encoded = bytes[channel] / 255.0f;
                result[channel] = IsSrgb() && channel < 3u ?
                    (encoded <= 0.04045f ? encoded / 12.92f : std::pow((encoded + 0.055f) / 1.055f, 2.4f)) : encoded;
            }
            return result;
        }
    };

    struct Query
    {
        std::string _label;
        std::string _category;
        unsigned _texture_index = 0u;
        D3D12_SAMPLER_DESC _sampler{};
        float _u = 0.5f;
        float _v = 0.5f;
        float _lod = 0.0f;
        float _manual_bias = 0.0f;
        unsigned _material_mode = 0u;
    };

    bool Address(int &coordinate, int size, D3D12_TEXTURE_ADDRESS_MODE mode)
    {
        if (mode == D3D12_TEXTURE_ADDRESS_MODE_BORDER && (coordinate < 0 || coordinate >= size)) return false;
        if (mode == D3D12_TEXTURE_ADDRESS_MODE_WRAP) coordinate = (coordinate % size + size) % size;
        else if (mode == D3D12_TEXTURE_ADDRESS_MODE_MIRROR)
        {
            coordinate = (coordinate % (2 * size) + 2 * size) % (2 * size);
            if (coordinate >= size) coordinate = 2 * size - 1 - coordinate;
        }
        else coordinate = std::clamp(coordinate, 0, size - 1);
        return true;
    }

    // Independent scalar oracle: does not call production sampling or sampler conversion.
    Color SampleMipOracle(const TextureFixture &texture, const Query &query, unsigned mip)
    {
        const int size = std::max(1u, texture._width >> mip);
        const auto fetch = [&](int x, int y)
        {
            const bool inside_x = Address(x, size, query._sampler.AddressU);
            const bool inside_y = Address(y, size, query._sampler.AddressV);
            return inside_x && inside_y ? texture.Texel(mip, x, y) :
                Color{query._sampler.BorderColor[0], query._sampler.BorderColor[1], query._sampler.BorderColor[2], query._sampler.BorderColor[3]};
        };
        if (query._sampler.Filter == D3D12_FILTER_MIN_MAG_MIP_POINT)
            return fetch(static_cast<int>(std::floor(query._u * size)), static_cast<int>(std::floor(query._v * size)));
        const float x = query._u * size - 0.5f, y = query._v * size - 0.5f;
        const int left = static_cast<int>(std::floor(x)), top = static_cast<int>(std::floor(y));
        const float amount_x = x - left, amount_y = y - top;
        const auto a = fetch(left, top), b = fetch(left + 1, top), c = fetch(left, top + 1), d = fetch(left + 1, top + 1);
        Color result{};
        for (unsigned channel = 0u; channel < 4u; ++channel)
            result[channel] = (a[channel] * (1.0f - amount_x) + b[channel] * amount_x) * (1.0f - amount_y) +
                              (c[channel] * (1.0f - amount_x) + d[channel] * amount_x) * amount_y;
        return result;
    }

    Color SampleOracle(const TextureFixture &texture, const Query &query)
    {
        // D3D sample_l honors native MipLODBias as well as the shader's separate manual offset.
        const float requested_lod = query._lod + query._manual_bias + query._sampler.MipLODBias;
        const float lod = std::clamp(std::clamp(requested_lod, query._sampler.MinLOD, query._sampler.MaxLOD),
                                     0.0f, static_cast<float>(texture._mips - 1u));
        if (query._sampler.Filter == D3D12_FILTER_MIN_MAG_MIP_POINT || query._sampler.Filter == D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT)
            return SampleMipOracle(texture, query, static_cast<unsigned>(std::floor(lod + 0.5f)));
        const unsigned low = static_cast<unsigned>(std::floor(lod)), high = std::min(low + 1u, texture._mips - 1u);
        const auto a = SampleMipOracle(texture, query, low), b = SampleMipOracle(texture, query, high);
        const float amount = lod - low;
        Color result{};
        for (unsigned channel = 0u; channel < 4u; ++channel) result[channel] = a[channel] * (1.0f - amount) + b[channel] * amount;
        return result;
    }

    LT::CpuTextureSnapshot BuildCpuTexture(const TextureFixture &fixture)
    {
        LT::CpuTextureSnapshot result;
        for (unsigned mip = 0u; mip < fixture._mips; ++mip)
        {
            LT::CpuTextureMip value;
            value._width = value._height = std::max(1u, fixture._width >> mip);
            for (unsigned y = 0u; y < value._height; ++y)
                for (unsigned x = 0u; x < value._width; ++x)
                {
                    const auto color = fixture.Texel(mip, x, y);
                    value._texels.emplace_back(color[0], color[1], color[2], color[3]);
                }
            result._mips.push_back(std::move(value));
        }
        Require(LT::ValidateCpuTexture(result), "test-owned CPU texture fixture is invalid");
        return result;
    }

    LT::CpuTextureSampler BuildCpuSampler(const Query &query)
    {
        LT::CpuTextureSampler result;
        switch (query._sampler.Filter)
        {
            case D3D12_FILTER_MIN_MAG_MIP_POINT: result._filter = LT::CpuTextureFilter::kPoint; break;
            case D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT: result._filter = LT::CpuTextureFilter::kBilinear; break;
            case D3D12_FILTER_MIN_MAG_MIP_LINEAR: result._filter = LT::CpuTextureFilter::kTrilinear; break;
            case D3D12_FILTER_ANISOTROPIC:
                result._filter = query._sampler.MaxAnisotropy == 1u ? LT::CpuTextureFilter::kTrilinear : LT::CpuTextureFilter::kAnisotropic;
                break;
            default: throw std::runtime_error("test has an unhandled native sampler filter");
        }
        const auto address = [](D3D12_TEXTURE_ADDRESS_MODE mode)
        {
            switch (mode)
            {
                case D3D12_TEXTURE_ADDRESS_MODE_WRAP: return LT::CpuTextureAddress::kRepeat;
                case D3D12_TEXTURE_ADDRESS_MODE_CLAMP: return LT::CpuTextureAddress::kClamp;
                case D3D12_TEXTURE_ADDRESS_MODE_MIRROR: return LT::CpuTextureAddress::kMirror;
                case D3D12_TEXTURE_ADDRESS_MODE_BORDER: return LT::CpuTextureAddress::kBorder;
                default: throw std::runtime_error("test has an unhandled native sampler address");
            }
        };
        result._address_u = address(query._sampler.AddressU); result._address_v = address(query._sampler.AddressV);
        result._mip_bias = query._sampler.MipLODBias; result._min_lod = query._sampler.MinLOD; result._max_lod = query._sampler.MaxLOD;
        result._border_color = {query._sampler.BorderColor[0], query._sampler.BorderColor[1], query._sampler.BorderColor[2], query._sampler.BorderColor[3]};
        return result;
    }

    std::array<Color, kRecordsPerQuery - 1u> MaterialOracle(Color sample, unsigned mode)
    {
        if (mode == 4u) sample.fill(1.0f);
        const float roughness = mode == 2u ? 3.0f : mode == 3u ? 0.0f : 0.8f;
        const float metallic = std::clamp((mode == 2u ? 4.0f : 0.6f) * sample[0], 0.0f, 1.0f);
        const bool glass = mode == 3u && metallic < 1.0f;
        const Color albedo{0.8f * sample[0], 0.4f * sample[1], 0.2f * sample[2],
                           mode == 3u || mode == 5u ? std::clamp(0.6f * sample[3], 0.0f, 1.0f) : 1.0f};
        const Color emission = mode == 2u ? Color{0.0f, 0.0f, 0.0f, 1.0f} :
            mode == 1u || mode == 4u ? Color{4.0f, 2.0f, 1.0f, 0.0f} : Color{2.0f * sample[0], 2.0f * sample[1], 2.0f * sample[2], 0.0f};
        auto result = std::array<Color, kRecordsPerQuery - 1u>{albedo, emission,
            Color{metallic, 0.2f, mode == 5u ? 1.0001f : 1.5f, mode == 3u ? 0.7f : 0.0f},
            Color{0.0f, 0.2f, 0.3f, glass ? 1.0f : 0.0f}, Color{glass ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f}};
        result[1][3] = std::clamp(roughness * sample[0], 0.0f, 1.0f);
        return result;
    }

    std::array<Color, kRecordsPerQuery - 1u> EvaluateCpuMaterial(const LT::CpuTextureTexel &sample_value, unsigned mode)
    {
        LT::PathMaterialParameters parameters{};
        parameters._base_color = {0.8f, 0.4f, 0.2f}; parameters._opacity = 0.6f;
        parameters._roughness = mode == 2u ? 3.0f : mode == 3u ? 0.0f : 0.8f;
        parameters._metallic = mode == 2u ? 4.0f : 0.6f; parameters._anisotropy = 0.2f;
        parameters._ior = mode == 5u ? 0.2f : 1.5f; parameters._transmission = mode == 3u ? 0.7f : 0.0f;
        parameters._sigma_a = {-0.1f, 0.2f, 0.3f}; parameters._emission = {2.0f, 1.0f, 0.5f};
        parameters._emission_strength = mode == 2u ? -1.0f : 2.0f; parameters._alpha_blend = mode == 3u || mode == 5u;
        const auto sample = mode == 4u ? LT::CpuTextureTexel(1.0f, 1.0f, 1.0f, 1.0f) : sample_value;
        const auto material = LT::EvaluatePathMaterialSamples(parameters, sample.xyz, sample.w, sample.x, sample.x, sample.xyz, mode != 1u && mode != 4u);
        return {Color{material._albedo.x, material._albedo.y, material._albedo.z, material._opacity},
                Color{material._emission.x, material._emission.y, material._emission.z, material._roughness},
                Color{material._metallic, material._anisotropy, material._ior, material._transmission},
                Color{material._sigma_a.x, material._sigma_a.y, material._sigma_a.z, material._is_glass ? 1.0f : 0.0f},
                Color{material._is_smooth_dielectric ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f}};
    }

    D3D12_SAMPLER_DESC MakeSampler(D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE address)
    {
        D3D12_SAMPLER_DESC result{};
        result.Filter = filter;
        result.AddressU = result.AddressV = result.AddressW = address;
        result.MaxAnisotropy = 16u;
        result.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        result.MaxLOD = std::numeric_limits<float>::max();
        result.BorderColor[0] = 0.125f;
        result.BorderColor[1] = 0.5f;
        result.BorderColor[2] = 0.875f;
        result.BorderColor[3] = 0.25f;
        return result;
    }

    std::vector<Query> MakeQueries()
    {
        std::vector<Query> result;
        constexpr D3D12_FILTER kFilters[]{D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT,
                                         D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_FILTER_ANISOTROPIC};
        constexpr D3D12_TEXTURE_ADDRESS_MODE kAddresses[]{D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
                                                         D3D12_TEXTURE_ADDRESS_MODE_MIRROR, D3D12_TEXTURE_ADDRESS_MODE_BORDER};
        for (unsigned texture = 0u; texture < 4u; ++texture)
            for (unsigned filter = 0u; filter < 4u; ++filter)
                for (unsigned address = 0u; address < 4u; ++address)
                    for (const auto uv : {std::array<float, 2>{0.5f, 0.5f}, {-0.125f, 1.125f}, {0.375f, 0.625f}})
                    {
                        Query query;
                        query._label = "texture-" + std::to_string(texture) + "-filter-" + std::to_string(filter) +
                                       "-address-" + std::to_string(address) + "-uv-" + std::to_string(result.size());
                        query._texture_index = texture;
                        query._sampler = MakeSampler(kFilters[filter], kAddresses[address]);
                        query._u = uv[0]; query._v = uv[1]; query._lod = 0.25f;
                        result.push_back(query);
                    }
        for (unsigned texture = 0u; texture < 4u; ++texture)
            for (const float lod : {-2.0f, 0.0f, 0.25f, 1.25f, 5.0f})
                for (const float bias : {-1.0f, 0.0f, 1.0f})
                {
                    Query query;
                    query._texture_index = texture;
                    query._sampler = MakeSampler(D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
                    query._label = "native-bias-" + std::to_string(bias) + "-lod-" + std::to_string(lod) + "-texture-" + std::to_string(texture);
                    query._lod = lod;
                    query._sampler.MipLODBias = bias;
                    result.push_back(query);
                    query._sampler.MipLODBias = 0.0f;
                    query._manual_bias = bias;
                    query._label = "manual-bias-" + std::to_string(bias) + "-lod-" + std::to_string(lod) + "-texture-" + std::to_string(texture);
                    result.push_back(query);
                }
        for (unsigned texture = 0u; texture < 4u; ++texture)
            for (const auto interval : {std::array<float, 2>{0.0f, 0.0f}, {1.0f, 1.0f}, {0.25f, 1.25f}})
                for (float lod : {-2.0f, 4.0f})
                {
                    Query query;
                    query._label = "lod-clamp-" + std::to_string(result.size());
                    query._texture_index = texture;
                    query._sampler = MakeSampler(D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
                    query._sampler.MinLOD = interval[0]; query._sampler.MaxLOD = interval[1]; query._lod = lod;
                    result.push_back(query);
                }
        for (unsigned texture = 0u; texture < 4u; ++texture)
            for (const auto filter : kFilters)
            {
                Query query;
                query._texture_index = texture;
                query._sampler = MakeSampler(filter, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
                query._u = query._v = texture == 0u || texture == 2u ? 0.125f : 0.25f;
                query._label = "first-texel-srgb-toe-" + std::to_string(result.size());
                result.push_back(query);
                for (bool border_u : {false, true})
                {
                    query._sampler.AddressU = border_u ? D3D12_TEXTURE_ADDRESS_MODE_BORDER : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
                    query._sampler.AddressV = border_u ? D3D12_TEXTURE_ADDRESS_MODE_MIRROR : D3D12_TEXTURE_ADDRESS_MODE_BORDER;
                    query._u = -0.1f; query._v = 1.0f;
                    query._label = "mixed-address-edge-" + std::to_string(result.size());
                    result.push_back(query);
                }
            }
        for (unsigned texture = 0u; texture < 4u; ++texture)
            for (unsigned anisotropy : {1u, 2u, 4u, 16u})
                for (float lod : {-1.0f, 0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.25f, 1.75f, 2.0f})
                {
                    Query query;
                    query._texture_index = texture;
                    query._category = "anisotropic-matrix";
                    query._label = "aniso-texture-" + std::to_string(texture) + "-max-" + std::to_string(anisotropy) + "-lod-" + std::to_string(lod);
                    query._sampler = MakeSampler(D3D12_FILTER_ANISOTROPIC, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
                    query._sampler.MaxAnisotropy = anisotropy;
                    query._lod = lod;
                    result.push_back(query);
                }
        for (unsigned texture = 0u; texture < 4u; ++texture)
            for (const auto filter : kFilters)
                for (const float endpoint : {0.0f, 1.0f})
                {
                    Query query;
                    query._texture_index = texture;
                    query._category = "border-endpoint";
                    query._label = "border-endpoint-texture-" + std::to_string(texture) + "-" + std::to_string(result.size());
                    query._sampler = MakeSampler(filter, D3D12_TEXTURE_ADDRESS_MODE_BORDER);
                    std::fill(std::begin(query._sampler.BorderColor), std::end(query._sampler.BorderColor), endpoint);
                    query._u = -0.125f; query._v = 1.125f; query._lod = 0.25f;
                    result.push_back(query);
                }
        Require(result.size() <= kOutputCapacity, "too many material GPU queries");
        for (unsigned index = 0u; index < result.size(); ++index)
        {
            auto &query = result[index];
            query._material_mode = index % 6u;
            if (!query._category.empty()) continue;
            if (query._sampler.Filter == D3D12_FILTER_ANISOTROPIC) query._category = "anisotropic-baseline";
            else if (query._sampler.AddressU == D3D12_TEXTURE_ADDRESS_MODE_BORDER || query._sampler.AddressV == D3D12_TEXTURE_ADDRESS_MODE_BORDER)
                query._category = query._texture_index == 2u ? "srgb-arbitrary-border" : "linear-arbitrary-border";
            else if (query._label.starts_with("native-bias")) query._category = "native-bias";
            else if (query._label.starts_with("manual-bias")) query._category = "manual-bias";
            else query._category = "ordinary";
        }
        return result;
    }

    class GpuFixture
    {
    public:
        GpuFixture(ID3D12Device *device, const std::vector<unsigned char> &bytecode,
                   const std::vector<TextureFixture> &textures, const std::vector<Query> &queries) : _device(device)
        {
            D3D12_COMMAND_QUEUE_DESC queue{};
            CheckHr(device->CreateCommandQueue(&queue, IID_PPV_ARGS(&_queue)));
            CheckHr(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&_allocator)));
            CheckHr(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, _allocator.Get(), nullptr, IID_PPV_ARGS(&_command)));
            CheckHr(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_fence)));
            D3D12_DESCRIPTOR_HEAP_DESC heap{};
            heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            heap.NumDescriptors = static_cast<UINT>(textures.size());
            CheckHr(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_textures_heap)));
            heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
            heap.NumDescriptors = static_cast<UINT>(queries.size());
            CheckHr(device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_samplers_heap)));
            const UINT stride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
            auto handle = _samplers_heap->GetCPUDescriptorHandleForHeapStart();
            for (const auto &query : queries) { device->CreateSampler(&query._sampler, handle); handle.ptr += stride; }
            D3D12_DESCRIPTOR_RANGE ranges[2]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 0u, 0u, 0u},
                                             {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 1u, 0u, 0u, 0u}};
            D3D12_ROOT_PARAMETER parameters[4]{};
            for (unsigned index = 0u; index < 2u; ++index)
            {
                parameters[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                parameters[index].DescriptorTable = {1u, &ranges[index]};
            }
            parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            parameters[2].Descriptor.ShaderRegister = 0u;
            parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            parameters[3].Constants = {0u, 0u, 6u};
            D3D12_ROOT_SIGNATURE_DESC root{};
            root.NumParameters = 4u; root.pParameters = parameters;
            ComPtr<ID3DBlob> serialized, errors;
            CheckHr(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors));
            CheckHr(device->CreateRootSignature(0u, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&_root)));
            D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
            pipeline.pRootSignature = _root.Get(); pipeline.CS = {bytecode.data(), bytecode.size()};
            CheckHr(device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&_pipeline)));
            _output = Buffer(kOutputCapacity * kRecordsPerQuery * sizeof(Color), D3D12_HEAP_TYPE_DEFAULT,
                             D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            _readback = Buffer(kOutputCapacity * kRecordsPerQuery * sizeof(Color), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            for (unsigned index = 0u; index < textures.size(); ++index) UploadTexture(textures[index], index);
        }

        std::vector<Color> Dispatch(const std::vector<Query> &queries)
        {
            ID3D12DescriptorHeap *heaps[]{_textures_heap.Get(), _samplers_heap.Get()};
            _command->SetDescriptorHeaps(2u, heaps);
            _command->SetComputeRootSignature(_root.Get());
            _command->SetPipelineState(_pipeline.Get());
            _command->SetComputeRootUnorderedAccessView(2u, _output->GetGPUVirtualAddress());
            const UINT texture_stride = _device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            const UINT sampler_stride = _device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
            for (unsigned index = 0u; index < queries.size(); ++index)
            {
                const auto &query = queries[index];
                auto texture = _textures_heap->GetGPUDescriptorHandleForHeapStart(); texture.ptr += query._texture_index * texture_stride;
                auto sampler = _samplers_heap->GetGPUDescriptorHandleForHeapStart(); sampler.ptr += index * sampler_stride;
                _command->SetComputeRootDescriptorTable(0u, texture);
                _command->SetComputeRootDescriptorTable(1u, sampler);
                const std::array<unsigned, 6> constants{index, std::bit_cast<unsigned>(query._u), std::bit_cast<unsigned>(query._v),
                    std::bit_cast<unsigned>(query._lod), std::bit_cast<unsigned>(query._manual_bias), query._material_mode};
                _command->SetComputeRoot32BitConstants(3u, static_cast<unsigned>(constants.size()), constants.data(), 0u);
                _command->Dispatch(1u, 1u, 1u);
            }
            Transition(_output.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            _command->CopyResource(_readback.Get(), _output.Get());
            CheckHr(_command->Close());
            ID3D12CommandList *commands[]{_command.Get()};
            _queue->ExecuteCommandLists(1u, commands);
            CheckHr(_queue->Signal(_fence.Get(), 1u));
            HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            Require(event != nullptr, "CreateEventW failed");
            const HRESULT signal_result = _fence->SetEventOnCompletion(1u, event);
            if (FAILED(signal_result)) { CloseHandle(event); CheckHr(signal_result); }
            const DWORD wait_result = WaitForSingleObject(event, 30000u);
            CloseHandle(event);
            Require(wait_result == WAIT_OBJECT_0, "material GPU completion timeout");
            const D3D12_RANGE range{0u, queries.size() * kRecordsPerQuery * sizeof(Color)};
            Color *mapped = nullptr;
            CheckHr(_readback->Map(0u, &range, reinterpret_cast<void **>(&mapped)));
            std::vector<Color> result(mapped, mapped + queries.size() * kRecordsPerQuery);
            const D3D12_RANGE empty{0u, 0u}; _readback->Unmap(0u, &empty);
            return result;
        }

    private:
        ComPtr<ID3D12Resource> Buffer(UINT64 size, D3D12_HEAP_TYPE heap_type, D3D12_RESOURCE_STATES state,
                                     D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
        {
            D3D12_HEAP_PROPERTIES heap{}; heap.Type = heap_type;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; desc.Width = size; desc.Height = 1u;
            desc.DepthOrArraySize = desc.MipLevels = 1u; desc.SampleDesc.Count = 1u; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; desc.Flags = flags;
            ComPtr<ID3D12Resource> result;
            CheckHr(_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&result)));
            return result;
        }

        void Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
            _command->ResourceBarrier(1u, &barrier);
        }

        void UploadTexture(const TextureFixture &fixture, unsigned index)
        {
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; desc.Width = desc.Height = fixture._width;
            desc.DepthOrArraySize = 1u; desc.MipLevels = static_cast<UINT16>(fixture._mips); desc.Format = fixture._format; desc.SampleDesc.Count = 1u;
            D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            ComPtr<ID3D12Resource> texture;
            CheckHr(_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&texture)));
            std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 3> footprints{}; UINT64 size = 0u;
            _device->GetCopyableFootprints(&desc, 0u, desc.MipLevels, 0u, footprints.data(), nullptr, nullptr, &size);
            auto upload = Buffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            unsigned char *mapped = nullptr; const D3D12_RANGE empty{0u, 0u};
            CheckHr(upload->Map(0u, &empty, reinterpret_cast<void **>(&mapped)));
            for (unsigned mip = 0u; mip < fixture._mips; ++mip)
            {
                const auto &footprint = footprints[mip];
                for (unsigned y = 0u; y < footprint.Footprint.Height; ++y)
                    for (unsigned x = 0u; x < footprint.Footprint.Width; ++x)
                    {
                        const auto value = fixture.Texel(mip, x, y); const auto bytes = fixture.Bytes(mip, x, y);
                        const size_t pixel_size = fixture.IsByte() ? 4u : sizeof(Color);
                        std::memcpy(mapped + footprint.Offset + y * footprint.Footprint.RowPitch + x * pixel_size,
                                    fixture.IsByte() ? static_cast<const void *>(bytes.data()) : static_cast<const void *>(value.data()), pixel_size);
                    }
            }
            upload->Unmap(0u, nullptr);
            for (unsigned mip = 0u; mip < fixture._mips; ++mip)
            {
                D3D12_TEXTURE_COPY_LOCATION source{}; source.pResource = upload.Get();
                source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; source.PlacedFootprint = footprints[mip];
                D3D12_TEXTURE_COPY_LOCATION target{}; target.pResource = texture.Get();
                target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; target.SubresourceIndex = mip;
                _command->CopyTextureRegion(&target, 0u, 0u, 0u, &source, nullptr);
            }
            Transition(texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{}; srv.Format = desc.Format; srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv.Texture2D.MipLevels = desc.MipLevels;
            auto handle = _textures_heap->GetCPUDescriptorHandleForHeapStart();
            handle.ptr += index * _device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            _device->CreateShaderResourceView(texture.Get(), &srv, handle);
            _textures.push_back(texture); _uploads.push_back(upload);
        }

        ID3D12Device *_device = nullptr;
        ComPtr<ID3D12CommandQueue> _queue;
        ComPtr<ID3D12CommandAllocator> _allocator;
        ComPtr<ID3D12GraphicsCommandList> _command;
        ComPtr<ID3D12Fence> _fence;
        ComPtr<ID3D12DescriptorHeap> _textures_heap, _samplers_heap;
        ComPtr<ID3D12RootSignature> _root;
        ComPtr<ID3D12PipelineState> _pipeline;
        ComPtr<ID3D12Resource> _output, _readback;
        std::vector<ComPtr<ID3D12Resource>> _textures, _uploads;
    };

    ComPtr<ID3D12Device> SelectDevice(std::wstring &name)
    {
        ComPtr<IDXGIFactory7> factory; CheckHr(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory)));
        for (UINT index = 0u;; ++index)
        {
            ComPtr<IDXGIAdapter4> adapter;
            const auto status = factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
            if (status == DXGI_ERROR_NOT_FOUND) break;
            CheckHr(status);
            DXGI_ADAPTER_DESC3 desc{}; CheckHr(adapter->GetDesc3(&desc));
            if ((desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE) != 0u) continue;
            ComPtr<ID3D12Device> device;
            if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) continue;
            D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_1};
            if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) || model.HighestShaderModel < D3D_SHADER_MODEL_6_1)
                continue;
            name = desc.Description; return device;
        }
        throw std::runtime_error("no hardware D3D12 feature-level 12 adapter");
    }

    bool Compare(Color actual, Color expected, float tolerance, float &max_error)
    {
        bool match = true;
        for (unsigned channel = 0u; channel < 4u; ++channel)
        {
            const float error = std::abs(actual[channel] - expected[channel]);
            if (std::isfinite(error)) max_error = std::max(max_error, error);
            match &= std::isfinite(actual[channel]) && error <= tolerance;
        }
        return match;
    }

    unsigned WriteDebugMessages(ID3D12Device *device, const fs::path &path)
    {
        ComPtr<ID3D12InfoQueue> queue;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&queue)))) return 0u;
        unsigned errors = 0u;
        std::ofstream log(path);
        for (UINT64 index = 0u; index < queue->GetNumStoredMessagesAllowedByRetrievalFilter(); ++index)
        {
            SIZE_T size = 0u; CheckHr(queue->GetMessage(index, nullptr, &size));
            std::vector<unsigned char> storage(size);
            auto *message = reinterpret_cast<D3D12_MESSAGE *>(storage.data());
            CheckHr(queue->GetMessage(index, message, &size));
            if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++errors;
            log << static_cast<unsigned>(message->Severity) << ',' << message->ID << ',' << message->pDescription << '\n';
        }
        Require(log.good(), "failed to write D3D12 messages");
        return errors;
    }

    struct CategoryResults
    {
        unsigned _queries = 0u;
        unsigned _gpu_sample_failures = 0u;
        unsigned _cpu_sample_failures = 0u;
        unsigned _cpu_unsupported = 0u;
        unsigned _gpu_material_failures = 0u;
        unsigned _cpu_material_failures = 0u;
        unsigned _gpu_evaluator_failures = 0u;
    };
}

int wmain(int argc, wchar_t **argv)
{
    try
    {
        Require(argc == 3, "usage: LightTransportMaterialGpuSmoke <output-directory> <compiled-probe.dxil>");
        const fs::path output = fs::absolute(argv[1]).lexically_normal();
        const auto path_text = output.generic_wstring();
        Require(path_text.starts_with(L"F:/AiluEngine/TestArtifacts/"), "output must be under F:/AiluEngine/TestArtifacts/");
        fs::create_directories(output);
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
        std::wstring adapter_name; const auto device = SelectDevice(adapter_name);
        const std::vector<TextureFixture> textures{{4u, 3u, DXGI_FORMAT_R32G32B32A32_FLOAT}, {2u, 2u, DXGI_FORMAT_R32G32B32A32_FLOAT},
            {4u, 3u, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB}, {2u, 2u, DXGI_FORMAT_R8G8B8A8_UNORM}};
        const auto queries = MakeQueries();
        GpuFixture fixture(device.Get(), ReadFile(argv[2]), textures, queries);
        const auto actual = fixture.Dispatch(queries);
        std::vector<LT::CpuTextureSnapshot> cpu_textures;
        for (const auto &texture : textures) cpu_textures.push_back(BuildCpuTexture(texture));
        unsigned failures = 0u, cpu_failures = 0u, cpu_unsupported = 0u, gpu_material_failures = 0u, cpu_material_failures = 0u;
        unsigned gpu_evaluator_failures = 0u;
        std::map<std::string, CategoryResults> categories;
        float max_error = 0.0f, cpu_max_error = 0.0f, gpu_material_max_error = 0.0f, cpu_material_max_error = 0.0f;
        const Color first_literal{0.3125f, 0.3125f, 0.75f, 0.4375f}; float ignored_error = 0.0f;
        Require(Compare(SampleOracle(textures[0], queries[0]), first_literal, 1e-6f, ignored_error), "independent oracle disagrees with literal texel");
        Color perturbed = first_literal; perturbed[1] += 0.1f;
        Require(!Compare(perturbed, first_literal, kSampleTolerance, ignored_error), "sample comparator missed a deliberate 0.1 perturbation");
        perturbed = first_literal; perturbed[0] = std::numeric_limits<float>::quiet_NaN();
        Require(!Compare(perturbed, first_literal, kSampleTolerance, ignored_error), "sample comparator accepted deliberate NaN");
        std::ofstream csv(output / "material-gpu-samples.csv");
        csv << "query,label,category,texture,filter,max_anisotropy,u,v,lod,manual_bias,native_bias,min_lod,max_lod,material_mode,"
               "r,g,b,a,oracle_r,oracle_g,oracle_b,oracle_a,cpu_r,cpu_g,cpu_b,cpu_a,cpu_supported,"
               "gpu_pass,cpu_pass,gpu_material_pass,cpu_material_pass,gpu_evaluator_pass,aniso_floor_pass,aniso_nearest_pass\n";
        std::ofstream material_csv(output / "material-gpu-evaluations.csv");
        material_csv << "query,mode,record,gpu_r,gpu_g,gpu_b,gpu_a,oracle_r,oracle_g,oracle_b,oracle_a,cpu_r,cpu_g,cpu_b,cpu_a,"
                        "gpu_pass,cpu_pass,gpu_evaluator_pass\n";
        for (unsigned index = 0u; index < queries.size(); ++index)
        {
            const auto &query = queries[index];
            const auto expected = SampleOracle(textures[query._texture_index], query);
            const auto &value = actual[index * kRecordsPerQuery];
            const auto cpu_sampler = BuildCpuSampler(query);
            const bool uses_border = query._sampler.AddressU == D3D12_TEXTURE_ADDRESS_MODE_BORDER ||
                                     query._sampler.AddressV == D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            const bool border_endpoints = std::all_of(std::begin(query._sampler.BorderColor), std::end(query._sampler.BorderColor),
                                                       [](float channel) { return channel == 0.0f || channel == 1.0f; });
            const bool srgb_border_supported = !textures[query._texture_index].IsSrgb() || !uses_border || border_endpoints;
            const bool cpu_supported = LT::ValidateCpuTextureSampler(cpu_sampler) && srgb_border_supported;
            const auto cpu_sample = cpu_supported ? LT::SampleCpuTexture(cpu_textures[query._texture_index], cpu_sampler,
                LT::float2(query._u, query._v), query._lod + query._manual_bias) : LT::CpuTextureTexel::kZero;
            const Color cpu_value{cpu_sample.x, cpu_sample.y, cpu_sample.z, cpu_sample.w};
            const bool match = Compare(value, expected, kSampleTolerance, max_error);
            const bool cpu_match = cpu_supported && Compare(cpu_value, expected, 2e-5f, cpu_max_error);
            const auto material_expected = MaterialOracle(expected, query._material_mode);
            const auto sampled_material_expected = MaterialOracle(value, query._material_mode);
            const auto cpu_material = cpu_supported ? EvaluateCpuMaterial(cpu_sample, query._material_mode) :
                std::array<Color, kRecordsPerQuery - 1u>{};
            bool gpu_material_match = true, cpu_material_match = cpu_supported, gpu_evaluator_match = true;
            for (unsigned record = 0u; record < material_expected.size(); ++record)
            {
                const auto &gpu_material = actual[index * kRecordsPerQuery + record + 1u];
                const bool gpu_record_match = Compare(gpu_material, material_expected[record], 2.0f * kSampleTolerance, gpu_material_max_error);
                const bool cpu_record_match = cpu_supported && Compare(cpu_material[record], material_expected[record], 4e-5f, cpu_material_max_error);
                float evaluator_error = 0.0f;
                const bool gpu_evaluator_record_match = Compare(gpu_material, sampled_material_expected[record], 2e-5f, evaluator_error);
                gpu_material_match &= gpu_record_match; cpu_material_match &= cpu_record_match; gpu_evaluator_match &= gpu_evaluator_record_match;
                material_csv << index << ',' << query._material_mode << ',' << record;
                for (float channel : gpu_material) material_csv << ',' << channel;
                for (float channel : material_expected[record]) material_csv << ',' << channel;
                for (float channel : cpu_material[record]) material_csv << ',' << channel;
                material_csv << ',' << gpu_record_match << ',' << (cpu_supported ? cpu_record_match ? "1" : "0" : "unsupported")
                             << ',' << gpu_evaluator_record_match << '\n';
            }
            if (!match) ++failures;
            if (!cpu_supported) ++cpu_unsupported;
            else if (!cpu_match) ++cpu_failures;
            if (!gpu_material_match) ++gpu_material_failures;
            if (cpu_supported && !cpu_material_match) ++cpu_material_failures;
            if (!gpu_evaluator_match) ++gpu_evaluator_failures;
            auto &category = categories[query._category];
            ++category._queries; category._gpu_sample_failures += !match; category._cpu_sample_failures += cpu_supported && !cpu_match;
            category._cpu_unsupported += !cpu_supported; category._gpu_material_failures += !gpu_material_match;
            category._cpu_material_failures += cpu_supported && !cpu_material_match; category._gpu_evaluator_failures += !gpu_evaluator_match;
            int aniso_floor_match = -1, aniso_nearest_match = -1;
            if (query._sampler.Filter == D3D12_FILTER_ANISOTROPIC)
            {
                const auto &texture = textures[query._texture_index];
                const float requested = query._lod + query._manual_bias + query._sampler.MipLODBias;
                const float level = std::clamp(std::clamp(requested, query._sampler.MinLOD, query._sampler.MaxLOD),
                                               0.0f, float(texture._mips - 1u));
                float alternative_error = 0.0f;
                aniso_floor_match = Compare(value, SampleMipOracle(texture, query, unsigned(std::floor(level))), kSampleTolerance, alternative_error);
                aniso_nearest_match = Compare(value, SampleMipOracle(texture, query, unsigned(std::floor(level + 0.5f))),
                                               kSampleTolerance, alternative_error);
            }
            csv << index << ',' << queries[index]._label << ',' << query._category << ',' << query._texture_index << ',' << query._sampler.Filter
                << ',' << query._sampler.MaxAnisotropy << ',' << query._u << ',' << query._v << ',' << query._lod << ',' << query._manual_bias
                << ',' << query._sampler.MipLODBias << ',' << query._sampler.MinLOD << ',' << query._sampler.MaxLOD << ',' << query._material_mode;
            for (float channel : value) csv << ',' << channel;
            for (float channel : expected) csv << ',' << channel;
            for (float channel : cpu_value) csv << ',' << channel;
            csv << ',' << cpu_supported << ',' << match << ',' << (cpu_supported ? cpu_match ? "1" : "0" : "unsupported") << ',' << gpu_material_match
                << ',' << (cpu_supported ? cpu_material_match ? "1" : "0" : "unsupported") << ',' << gpu_evaluator_match
                << ',' << aniso_floor_match << ',' << aniso_nearest_match << '\n';
        }
        const auto debug_errors = WriteDebugMessages(device.Get(), output / "d3d12-messages.log");
        std::ofstream binary(output / "material-gpu-readback.bin", std::ios::binary);
        binary.write(reinterpret_cast<const char *>(actual.data()), static_cast<std::streamsize>(actual.size() * sizeof(Color)));
        std::ofstream report(output / "material-gpu-results.json");
        const bool failed = failures || cpu_failures || cpu_unsupported || gpu_material_failures || cpu_material_failures ||
                            gpu_evaluator_failures || debug_errors;
        report << "{\"status\":\"" << (failed ? "fail" : "pass") << "\",\"queries\":" << queries.size()
               << ",\"gpu_sample_failures\":" << failures << ",\"max_abs_error\":" << max_error
               << ",\"cpu_sample_failures\":" << cpu_failures << ",\"cpu_max_abs_error\":" << cpu_max_error
               << ",\"cpu_unsupported\":" << cpu_unsupported << ",\"gpu_evaluator_failures\":" << gpu_evaluator_failures
               << ",\"gpu_material_failures\":" << gpu_material_failures << ",\"gpu_material_max_abs_error\":" << gpu_material_max_error
               << ",\"cpu_material_failures\":" << cpu_material_failures << ",\"cpu_material_max_abs_error\":" << cpu_material_max_error
               << ",\"debug_layer_enabled\":" << (debug ? "true" : "false") << ",\"d3d12_errors\":" << debug_errors
               << ",\"adapter\":\"" << std::string(adapter_name.begin(), adapter_name.end()) << "\",\"sample_tolerance\":" << kSampleTolerance
               << ",\"literal_texel_control\":\"pass\",\"comparator_negative_controls\":\"pass\","
                  "\"native_bias_contract\":\"SampleLevel honors native MipLODBias in addition to shader LOD/manual bias\","
                  "\"arbitrary_srgb_border_contract\":\"retained precision diagnostic; CPU does not claim hardware format-dependent border snapping\","
                  "\"validation\":\"native Compute SampleLevel and shared material numeric readback; "
                  "independent scalar oracle and CPU snapshot comparison\",\"categories\":{";
        bool first_category = true;
        for (const auto &[name, category] : categories)
        {
            if (!first_category) report << ',';
            first_category = false;
            const bool category_failed = category._gpu_sample_failures || category._cpu_sample_failures || category._cpu_unsupported ||
                                         category._gpu_material_failures || category._cpu_material_failures || category._gpu_evaluator_failures;
            report << '"' << name << "\":{\"status\":\"" << (category_failed ? "fail_or_unsupported" : "pass")
                   << "\",\"queries\":" << category._queries << ",\"gpu_sample_failures\":" << category._gpu_sample_failures
                   << ",\"cpu_sample_failures\":" << category._cpu_sample_failures << ",\"cpu_unsupported\":" << category._cpu_unsupported
                   << ",\"gpu_material_failures\":" << category._gpu_material_failures << ",\"cpu_material_failures\":" << category._cpu_material_failures
                   << ",\"gpu_evaluator_failures\":" << category._gpu_evaluator_failures << '}';
        }
        report << "}}\n";
        Require(csv.good() && material_csv.good() && binary.good() && report.good(), "failed to write material GPU evidence");
        std::cout << "LightTransportMaterialGpuSmoke " << (failed ? "FAIL" : "PASS") << " queries=" << queries.size()
                  << " gpu_sample_failures=" << failures << " cpu_sample_failures=" << cpu_failures
                  << " cpu_unsupported=" << cpu_unsupported << " gpu_evaluator_failures=" << gpu_evaluator_failures
                  << " gpu_material_failures=" << gpu_material_failures << " cpu_material_failures=" << cpu_material_failures
                  << " max_abs_error=" << max_error << " debug_errors=" << debug_errors << '\n';
        return failed ? 1 : 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportMaterialGpuSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
