#pragma once
#include <d3dx12.h>
#include "Framework/Core/Containers/Vector.h"
#include "RHI/DX12/D3DSampler.h"
namespace Ailu::RHI::DX12
{
    inline const std::array<SamplerDesc, 8> &GetStaticSamplerDescs()
    {
        static const std::array<SamplerDesc, 8> s_descs = []
        {
            std::array<SamplerDesc, 8> descs;
            for (std::size_t index = 0; index < 6; ++index)
            {
                auto &desc = descs[index];
                const auto address = index % 3 == 0 ? EAddressMode::kRepeat : index % 3 == 1 ? EAddressMode::kClamp : EAddressMode::kBorder;
                desc._address_u = desc._address_v = desc._address_w = address;
                if (index >= 3)
                {
                    desc._min_filter = desc._mag_filter = EFilter::kPoint;
                    desc._mip_filter = EMipmapFilter::kPoint;
                }
            }
            // s2 was explicitly transparent black; s5 used CD3DX12's opaque-white default.
            descs[5]._border_color = {1.0f, 1.0f, 1.0f, 1.0f};
            auto &shadow = descs[6];
            shadow._address_u = shadow._address_v = shadow._address_w = EAddressMode::kBorder;
            shadow._mip_filter = EMipmapFilter::kPoint;
            shadow._compare_enabled = true;
            shadow._compare_func = ECompareFunc::kLess;
            shadow._border_color = {0.0f, 0.0f, 0.0f, 1.0f};
            auto &anisotropic = descs[7];
            anisotropic._address_u = anisotropic._address_v = anisotropic._address_w = EAddressMode::kClamp;
            anisotropic._max_anisotropy = 16;
            return descs;
        }();
        return s_descs;
    }

    inline const Vector<CD3DX12_STATIC_SAMPLER_DESC> &GetStaticSamplers()
    {
        static const Vector<CD3DX12_STATIC_SAMPLER_DESC> s_samplers = []
        {
            Vector<CD3DX12_STATIC_SAMPLER_DESC> samplers;
            const auto &descs = GetStaticSamplerDescs();
            samplers.reserve(descs.size());
            for (UINT index = 0; index < descs.size(); ++index)
            {
                auto native = ToD3D12StaticSampler(descs[index], index);
                // Preserve the fixed palette's serialized root-signature ABI, including historically inactive native fields.
                native.MaxAnisotropy = 16;
                if (!descs[index]._compare_enabled) native.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
                if (!UsesSamplerBorder(descs[index])) native.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;
                samplers.emplace_back(native);
            }
            return samplers;
        }();
        return s_samplers;
    }
}
