#pragma once

#include "Render/CoreType.h"
#include "Render/PipelineState.h"
#include <cstddef>

namespace Ailu::Render
{
    // Process-local identity only. Persistent PsoKey continues to describe canonical native content.
    struct RuntimePsoKey
    {
        AILU_API RuntimePsoKey();
        AILU_API RuntimePsoKey(u64 snapshot_id, ETopology topology, const BlendState &blend,
            const RasterizerState &raster, const DepthStencilState &depth, const RenderTargetState &rt,
            u16 pass_index = 0u, ShaderVariantHash variant_hash = 0u);
        u64 _snapshot_id = 0u;
        u16 _pass_index = 0u;
        ShaderVariantHash _variant_hash = 0u;
        ETopology _topology = ETopology::kTriangle;
        BlendState _blend_state;
        RasterizerState _raster_state;
        DepthStencilState _depth_stencil_state;
        RenderTargetState _rt_state;

        bool operator==(const RuntimePsoKey &other) const
        {
            return _snapshot_id == other._snapshot_id && _pass_index == other._pass_index &&
                _variant_hash == other._variant_hash && _topology == other._topology &&
                _blend_state == other._blend_state && _raster_state == other._raster_state &&
                _depth_stencil_state == other._depth_stencil_state && _rt_state == other._rt_state;
        }
    };

    struct RuntimePsoKeyHash
    {
        AILU_API std::size_t operator()(const RuntimePsoKey &key) const;
    };

}
