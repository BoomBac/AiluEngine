#include "RHI/DX12/D3DResource.h"
#include "RHI/DX12/D3DCommandAccess.h"
#include <iostream>

namespace
{
    using namespace Ailu;
    using namespace Ailu::RHI::DX12;
    using namespace Ailu::RHI::DX12::D3DConvertUtils;
    using Render::EResourceState;
    unsigned s_checks = 0, s_failures = 0;

    void Check(bool condition, const char *name)
    {
        ++s_checks;
        if (!condition) { ++s_failures; std::cerr << "FAIL " << name << '\n'; }
    }

    struct OracleState
    {
        EResourceState _public_state;
        D3D12_RESOURCE_STATES _native_state;
    };

    // Independent expected SDK constants: do not derive this oracle from the conversion table.
    constexpr OracleState kStates[] = {
        {EResourceState::kCommon, D3D12_RESOURCE_STATE_COMMON},
        {EResourceState::kPresent, D3D12_RESOURCE_STATE_PRESENT},
        {EResourceState::kVertexAndConstantBuffer, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER},
        {EResourceState::kIndexBuffer, D3D12_RESOURCE_STATE_INDEX_BUFFER},
        {EResourceState::kRenderTarget, D3D12_RESOURCE_STATE_RENDER_TARGET},
        {EResourceState::kUnorderedAccess, D3D12_RESOURCE_STATE_UNORDERED_ACCESS},
        {EResourceState::kDepthWrite, D3D12_RESOURCE_STATE_DEPTH_WRITE},
        {EResourceState::kDepthRead, D3D12_RESOURCE_STATE_DEPTH_READ},
        {EResourceState::kNonPixelShaderResource, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE},
        {EResourceState::kPixelShaderResource, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE},
        {EResourceState::kStreamOut, D3D12_RESOURCE_STATE_STREAM_OUT},
        {EResourceState::kIndirectArgument, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT},
        {EResourceState::kCopyDest, D3D12_RESOURCE_STATE_COPY_DEST},
        {EResourceState::kCopySource, D3D12_RESOURCE_STATE_COPY_SOURCE},
        {EResourceState::kResolveDest, D3D12_RESOURCE_STATE_RESOLVE_DEST},
        {EResourceState::kResolveSource, D3D12_RESOURCE_STATE_RESOLVE_SOURCE},
        {EResourceState::kRaytracingAccelerationStructure, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE},
        {EResourceState::kShadingRateSource, D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE},
        {EResourceState::kGenericRead, D3D12_RESOURCE_STATE_GENERIC_READ},
        {EResourceState::kAllShaderResource, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE},
        {EResourceState::kPredication, D3D12_RESOURCE_STATE_PREDICATION},
        {EResourceState::kVideoDecodeRead, D3D12_RESOURCE_STATE_VIDEO_DECODE_READ},
        {EResourceState::kVideoDecodeWrite, D3D12_RESOURCE_STATE_VIDEO_DECODE_WRITE},
        {EResourceState::kVideoProcessRead, D3D12_RESOURCE_STATE_VIDEO_PROCESS_READ},
        {EResourceState::kVideoProcessWrite, D3D12_RESOURCE_STATE_VIDEO_PROCESS_WRITE},
        {EResourceState::kVideoEncodeRead, D3D12_RESOURCE_STATE_VIDEO_ENCODE_READ},
        {EResourceState::kVideoEncodeWrite, D3D12_RESOURCE_STATE_VIDEO_ENCODE_WRITE}};

    void MapStates()
    {
        for (const auto &state : kStates)
        {
            Check(FromALResState(state._public_state) == state._native_state, "single state native oracle");
            const auto expected = state._public_state == EResourceState::kPresent ? EResourceState::kCommon : state._public_state;
            Check(ToALResState(state._native_state) == expected, "single state reverse mapping");
        }
        Check(EResourceState::kCommon != EResourceState::kPresent, "Common and Present have distinct public identities");
        Check(FromALResState(EResourceState::kCommon) == FromALResState(EResourceState::kPresent), "native Common and Present share zero");
        Check(!Render::IsResourceStateCompatible(EResourceState::kCommon, EResourceState::kPresent), "Present requires explicit ownership state");
        Check(!Render::IsReadOnlyResourceState(EResourceState::kPresent), "Present grants no read capability");
        Check(!Render::IsReadOnlyResourceState(EResourceState::kStreamOut), "StreamOut is a write state");
    }

    void ReadCombinations()
    {
        constexpr OracleState kReads[] = {
            kStates[2], kStates[3], kStates[7], kStates[8], kStates[9], kStates[11],
            kStates[13], kStates[15], kStates[17], kStates[21], kStates[23], kStates[25]};
        for (u32 subset = 0; subset < (1u << 12); ++subset)
        {
            u32 public_bits = 0u, native_bits = 0u;
            for (u32 index = 0; index < 12; ++index)
                if ((subset & (1u << index)) != 0u)
                {
                    public_bits |= static_cast<u32>(kReads[index]._public_state);
                    native_bits |= static_cast<u32>(kReads[index]._native_state);
                }
            const auto public_state = static_cast<EResourceState>(public_bits);
            const auto native_state = static_cast<D3D12_RESOURCE_STATES>(native_bits);
            Check(FromALResState(public_state) == native_state, "read combination native oracle");
            Check(ToALResState(native_state) == public_state, "read combination reverse oracle");
            for (const auto &read : kReads)
            {
                const bool expected = subset != 0u && (native_bits & static_cast<u32>(read._native_state)) != 0u;
                Check(IsStateCompatible(native_state, read._native_state) == expected, "native read superset compatibility");
            }
        }
        Check(IsStateCompatible(D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE), "GenericRead satisfies shader read");
        Check(!IsStateCompatible(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE), "narrow read needs transition");
        Check(!IsStateCompatible(D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE), "write to read needs transition");
    }

    void InvalidStates()
    {
        for (u32 bit = 23; bit < 32; ++bit)
        {
            const auto invalid = static_cast<EResourceState>(1u << bit);
            D3D12_RESOURCE_STATES native_state = D3D12_RESOURCE_STATE_COPY_DEST;
            Check(!TryFromALResState(invalid, native_state) && native_state == D3D12_RESOURCE_STATE_COPY_DEST, "unknown public bits rejected unchanged");
            Check(!Render::IsResourceStateCompatible(invalid, invalid), "unknown bits never compatible");
        }
        for (const auto exclusive : {EResourceState::kPresent, EResourceState::kRenderTarget, EResourceState::kUnorderedAccess,
                                    EResourceState::kDepthWrite, EResourceState::kStreamOut, EResourceState::kCopyDest,
                                    EResourceState::kResolveDest, EResourceState::kRaytracingAccelerationStructure,
                                    EResourceState::kVideoDecodeWrite, EResourceState::kVideoProcessWrite, EResourceState::kVideoEncodeWrite})
        {
            const auto invalid = static_cast<EResourceState>(static_cast<u32>(exclusive) | static_cast<u32>(EResourceState::kPixelShaderResource));
            D3D12_RESOURCE_STATES native_state;
            Check(!TryFromALResState(invalid, native_state), "exclusive state combination rejected");
        }
        for (const u32 bits : {0x80000000u, 0x4000u, static_cast<u32>(D3D12_RESOURCE_STATE_COPY_DEST | D3D12_RESOURCE_STATE_COPY_SOURCE),
                               static_cast<u32>(D3D12_RESOURCE_STATE_STREAM_OUT | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                               static_cast<u32>(D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)})
        {
            EResourceState public_state = EResourceState::kPresent;
            Check(!TryToALResState(static_cast<D3D12_RESOURCE_STATES>(bits), public_state) && public_state == EResourceState::kPresent,
                  "invalid native masks rejected unchanged");
        }
        bool public_threw = false, native_threw = false;
        try { (void)FromALResState(static_cast<EResourceState>(0x80000000u)); }
        catch (const std::invalid_argument &) { public_threw = true; }
        try { (void)ToALResState(static_cast<D3D12_RESOURCE_STATES>(0x80000000u)); }
        catch (const std::invalid_argument &) { native_threw = true; }
        Check(public_threw && native_threw, "checked wrappers reject unsupported masks");
    }

    void AccessOracle()
    {
        using A = Ailu::RHI::EAccessType;
        using S = Ailu::RHI::EPipelineStage;
        struct AccessOracleState
        {
            A _access;
            S _stages;
            D3D12_RESOURCE_STATES _native_state;
        };
        constexpr AccessOracleState kAccessStates[] = {
            {A::kCommon, S::kNone, D3D12_RESOURCE_STATE_COMMON},
            {A::kPresent, S::kNone, D3D12_RESOURCE_STATE_PRESENT},
            {A::kShaderRead, S::kPixelShader, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE},
            {A::kShaderRead, S::kComputeShader, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE},
            {A::kShaderRead, S::kAllShaders, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE},
            {A::kStorageWrite, S::kComputeShader, D3D12_RESOURCE_STATE_UNORDERED_ACCESS},
            {A::kStorageWrite, S::kAccelerationStructureBuild, D3D12_RESOURCE_STATE_UNORDERED_ACCESS},
            {A::kStorageRead, S::kComputeShader, D3D12_RESOURCE_STATE_UNORDERED_ACCESS},
            {A::kColorAttachmentRead, S::kColorAttachment, D3D12_RESOURCE_STATE_RENDER_TARGET},
            {A::kColorAttachmentWrite, S::kColorAttachment, D3D12_RESOURCE_STATE_RENDER_TARGET},
            {A::kDepthStencilRead, S::kDepthStencil, D3D12_RESOURCE_STATE_DEPTH_READ},
            {A::kDepthStencilWrite, S::kDepthStencil, D3D12_RESOURCE_STATE_DEPTH_WRITE},
            {A::kCopyRead, S::kCopy, D3D12_RESOURCE_STATE_COPY_SOURCE},
            {A::kCopyWrite, S::kCopy, D3D12_RESOURCE_STATE_COPY_DEST},
            {A::kResolveRead, S::kResolve, D3D12_RESOURCE_STATE_RESOLVE_SOURCE},
            {A::kResolveWrite, S::kResolve, D3D12_RESOURCE_STATE_RESOLVE_DEST},
            {A::kVertexRead, S::kVertexInput, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER},
            {A::kIndexRead, S::kVertexInput, D3D12_RESOURCE_STATE_INDEX_BUFFER},
            {A::kUniformRead, S::kPixelShader, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER},
            {A::kIndirectRead, S::kDrawIndirect, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT},
            {A::kAccelerationStructureRead, S::kRayTracingShader, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE},
            {A::kAccelerationStructureWrite, S::kAccelerationStructureBuild, D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE},
            {A::kAccelerationStructureBuildRead, S::kAccelerationStructureBuild, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE},
            {A::kShaderRead | A::kStorageWrite | A::kStorageRead, S::kComputeShader, D3D12_RESOURCE_STATE_UNORDERED_ACCESS},
            {A::kColorAttachmentRead | A::kColorAttachmentWrite, S::kColorAttachment, D3D12_RESOURCE_STATE_RENDER_TARGET},
            {A::kDepthStencilRead | A::kDepthStencilWrite, S::kDepthStencil, D3D12_RESOURCE_STATE_DEPTH_WRITE},
            {A::kAccelerationStructureRead | A::kAccelerationStructureWrite, S::kAccelerationStructureBuild,
             D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE},
            {A::kDepthStencilRead | A::kShaderRead, S::kDepthStencil | S::kPixelShader,
             D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE},
            {A::kShaderRead | A::kVertexRead | A::kIndexRead | A::kUniformRead | A::kIndirectRead | A::kCopyRead,
             S::kAllShaders | S::kVertexInput | S::kDrawIndirect | S::kCopy, D3D12_RESOURCE_STATE_GENERIC_READ}};
        for (const auto &expected : kAccessStates)
        {
            Ailu::RHI::ResourceAccessDesc desc;
            desc._access = expected._access;
            desc._stages = expected._stages;
            Check(ToD3DResourceState(desc) == expected._native_state, "Access/stage native oracle");
            const auto tracked = ToTrackedResourceState(desc);
            Check(FromALResState(tracked) == expected._native_state, "Access adapter agrees with legacy mapping");
            if (expected._access == A::kPresent)
                Check(tracked == EResourceState::kPresent, "typed Present preserves explicit public ownership state");
        }
        for (const auto stage : {S::kVertexShader, S::kHullShader, S::kDomainShader, S::kGeometryShader, S::kComputeShader, S::kRayTracingShader})
        {
            Ailu::RHI::ResourceAccessDesc desc;
            desc._access = A::kShaderRead;
            desc._stages = stage;
            Check(ToD3DResourceState(desc) == D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, "every nonpixel shader stage");
            desc._stages |= S::kPixelShader;
            Check(ToD3DResourceState(desc) == D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, "mixed shader stage visibility");
        }
        for (const auto invalid : {A::kNone, A::kCopyRead | A::kCopyWrite, A::kShaderRead | A::kDepthStencilWrite,
                                   A::kPresent | A::kShaderRead, A::kCommon | A::kCopyRead,
                                   A::kAccelerationStructureRead | A::kShaderRead, A::kStorageRead | A::kShaderRead,
                                   static_cast<A>(1u << 20)})
        {
            Ailu::RHI::ResourceAccessDesc desc;
            desc._access = invalid;
            desc._stages = S::kAll;
            bool threw = false;
            try { (void)ToD3DResourceState(desc); }
            catch (const std::invalid_argument &) { threw = true; }
            Check(threw, "invalid Access union rejected before native submission");
        }
    }
}

int main()
{
    MapStates();
    ReadCombinations();
    InvalidStates();
    AccessOracle();
    std::cout << "RhiStateMappingSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0 ? 0 : 1;
}
