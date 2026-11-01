#include "Render/LegacyBuffer.h"
#include "Render/ResourcePool.h"
#include <array>
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <type_traits>

static_assert(sizeof(Ailu::Render::DrawIndexedArguments) == 20);
static_assert(offsetof(Ailu::Render::DrawIndexedArguments, _start_index_location) == 8);
static_assert(offsetof(Ailu::Render::DrawIndexedArguments, _base_vertex_location) == 12);
static_assert(std::is_unsigned_v<decltype(Ailu::Render::DrawIndexedArguments::_start_index_location)>);
static_assert(std::is_signed_v<decltype(Ailu::Render::DrawIndexedArguments::_base_vertex_location)>);

namespace Ailu::Render::FrameHelper
{
    u64 GetFrameCout() { return 1u; }
}

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    u32 s_checks = 0;
    u32 s_failures = 0;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (condition) return;
        ++s_failures;
        std::cerr << "FAIL: " << message << '\n';
    }

    template<typename Function>
    void CheckReject(Function &&function, const char *message)
    {
        bool rejected = false;
        try { function(); }
        catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected, message);
    }

    BufferDesc Structured(u32 stride = 16, u32 count = 4)
    {
        BufferDesc desc;
        desc._target = EGPUBufferTarget::kStructured;
        desc._element_size = stride;
        desc._element_num = count;
        return desc;
    }

    void CheckLegacySizeAndConstants()
    {
        CheckReject([] { NormalizeLegacyBufferDesc({}); }, "zero size and zero inferred bytes reject");
        auto implicit = Structured();
        auto explicit_size = implicit;
        explicit_size._size = 64;
        const auto canonical = NormalizeLegacyBufferDesc(implicit);
        Check(canonical._size == 64, "legacy element bytes are computed before narrowing");
        Check(canonical == NormalizeLegacyBufferDesc(explicit_size), "implicit and explicit effective sizes share a canonical legacy key");
        Check(Math::ALHash::Hasher<BufferDesc>{}(canonical) == Math::ALHash::Hasher<BufferDesc>{}(NormalizeLegacyBufferDesc(explicit_size)),
              "canonical legacy sizes share a hash");
        Check(NormalizeLegacyBufferDesc(canonical) == canonical, "legacy normalization is idempotent");
        implicit._element_num = 0x40000000u;
        implicit._element_size = 4;
        CheckReject([&] { NormalizeLegacyBufferDesc(implicit); }, "four GiB inferred bytes reject before u32 truncation");
        implicit._element_num = UINT32_MAX;
        implicit._element_size = UINT32_MAX;
        CheckReject([&] { NormalizeLegacyBufferDesc(implicit); }, "maximum element product rejects without wrapping");
        implicit = Structured();
        implicit._flags |= 0x10u;
        CheckReject([&] { NormalizeLegacyBufferDesc(implicit); }, "unknown legacy flags reject");
        implicit = Structured();
        implicit._target = static_cast<EGPUBufferTarget>(0x800);
        CheckReject([&] { NormalizeLegacyBufferDesc(implicit); }, "unknown legacy target rejects");

        for (const auto size : {1u, 255u, 256u, 257u})
        {
            BufferDesc desc;
            desc._size = size;
            const auto normalized = NormalizeLegacyBufferDesc(desc);
            const auto physical = RequireRhiBufferDesc(desc);
            Check(normalized._size == size, "constant legacy requested size stays unpadded");
            Check(normalized._flags == 0, "constant default writable SRV/UAV flags cannot create invalid upload views");
            Check(physical._size == size && physical._memory == RHI::EMemoryUsage::kCpuUpload, "legacy constant selects explicit upload memory");
            Check(RHI::HasAllFlags(physical._usage, RHI::EBufferUsage::kUniform | RHI::EBufferUsage::kCopySource),
                  "constant has uniform and source permissions");
            Check(!RHI::HasAnyFlags(physical._usage, RHI::EBufferUsage::kStorage | RHI::EBufferUsage::kCopyDestination),
                  "constant never gains GPU write permission");
            GPUBuffer buffer(desc);
            Check(buffer.GetRequestedSize() == size && !buffer.IsRandomAccess(), "frontend constructor stores normalized physical facts");
            CheckReject([&] { buffer.SetData(nullptr, 1); }, "null source rejects before frontend staging allocation");
            const u8 byte = 0;
            CheckReject([&] { buffer.SetData(&byte, size + 1); }, "frontend upload rejects beyond requested bytes before allocation");
        }
        BufferDesc conflicting;
        conflicting._size = 16;
        conflicting._target = EGPUBufferTarget::kConstant | EGPUBufferTarget::kStructured;
        CheckReject([&] { NormalizeLegacyBufferDesc(conflicting); }, "legacy constant cannot silently override another target");
        RHI::BufferDesc large{0x100000001ull, RHI::EBufferUsage::kCopySource, RHI::EMemoryUsage::kGpuOnly};
        GPUBuffer physical_buffer(large);
        Check(physical_buffer.GetRequestedSize() == large._size, "new frontend resource descriptor preserves size above u32");
        CheckReject([&] { physical_buffer.SetData(nullptr, 0); }, "GPU-only without CopyDestination rejects an upload even when empty");
        RHI::BufferDesc readback{16, RHI::EBufferUsage::kCopyDestination, RHI::EMemoryUsage::kCpuReadback};
        GPUBuffer readback_buffer(readback);
        CheckReject([&] { readback_buffer.SetData(nullptr, 0); }, "readback memory cannot become a CPU upload target");
    }

    void CheckLegacyViewsAndCounter()
    {
        for (const auto stride : {4u, 16u, 64u, 2048u})
        {
            const auto normalized = NormalizeLegacyBufferDesc(Structured(stride));
            Check(normalized._size == stride * 4, "legal structured stride retains its exact extent");
            Check(RequireRhiBufferDesc(normalized)._memory == RHI::EMemoryUsage::kGpuOnly, "structured view does not determine CPU memory visibility");
        }
        for (const auto stride : {0u, 1u, 2u, 3u, 5u, 2049u, 2052u})
        {
            auto desc = Structured(stride);
            desc._size = 16384;
            CheckReject([&] { NormalizeLegacyBufferDesc(desc); }, "invalid structured stride rejects before native descriptor creation");
        }
        auto desc = Structured();
        desc._element_num = 0;
        desc._size = 64;
        CheckReject([&] { NormalizeLegacyBufferDesc(desc); }, "zero structured view count rejects");
        desc = Structured();
        desc._size = 63;
        CheckReject([&] { NormalizeLegacyBufferDesc(desc); }, "structured view cannot exceed requested bytes");
        desc = Structured();
        desc._is_random_write = false;
        Check(!NormalizeLegacyBufferDesc(desc)._is_create_uav, "legacy read-only callers preserve dormant default UAV semantics");
        desc = Structured();
        desc._target |= EGPUBufferTarget::kRaw;
        CheckReject([&] { NormalizeLegacyBufferDesc(desc); }, "raw and structured default view interpretations conflict");

        desc = {};
        desc._target = EGPUBufferTarget::kRaw;
        desc._size = 16;
        Check(NormalizeLegacyBufferDesc(desc)._size == 16, "raw views derive dword count from resource bytes");
        desc._size = 15;
        CheckReject([&] { NormalizeLegacyBufferDesc(desc); }, "raw bytes must be dword aligned");
        desc._size = 16;
        desc._target |= EGPUBufferTarget::kCounter;
        CheckReject([&] { NormalizeLegacyBufferDesc(desc); }, "raw UAV cannot carry a structured counter");

        for (const auto target : {EGPUBufferTarget::kAppend, EGPUBufferTarget::kCounter, EGPUBufferTarget::kIndirectArguments})
        {
            desc = Structured();
            desc._target = target;
            desc._flags = 0;
            const auto normalized = NormalizeLegacyBufferDesc(desc);
            const auto physical = RequireRhiBufferDesc(desc);
            Check((normalized._target & EGPUBufferTarget::kCounter) != 0, "legacy append and indirect explicitly request a separate counter owner");
            Check(normalized._is_random_write && normalized._is_create_uav, "counter-bearing compatibility view requests writable UAV access");
            Check(physical._size == 64, "counter bytes never extend the main physical resource description");
            Check(RHI::HasAnyFlags(physical._usage, RHI::EBufferUsage::kStorage), "counter-bearing main resource carries storage permission");
        }

        desc = {};
        desc._target = EGPUBufferTarget::kNone;
        desc._size = 16;
        desc._element_num = 4;
        desc._element_size = 4;
        desc._format = EALGFormat::kALGFormatR32_UINT;
        Check(NormalizeLegacyBufferDesc(desc)._size == 16, "typed uint view fits the physical requested bytes");
        desc._element_num = 5;
        CheckReject([&] { NormalizeLegacyBufferDesc(desc); }, "typed element count cannot exceed requested bytes");
        desc._element_num = 0;
        CheckReject([&] { NormalizeLegacyBufferDesc(desc); }, "zero typed element count rejects");
        desc._element_num = 1;
        for (const auto format : {EALGFormat::kALGFormatUNKOWN, EALGFormat::kALGFormatR32_TYPELESS, EALGFormat::kALGFormatD32_FLOAT,
                                  EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB, EALGFormat::kALGFormatBC1_UNORM})
        {
            desc._format = format;
            CheckReject([&] { NormalizeLegacyBufferDesc(desc); }, "untyped/depth/sRGB/compressed typed buffer view rejects");
        }
    }

    void CheckAccelerationStructureAndTypedGeometry()
    {
        BufferDesc acceleration_structure;
        acceleration_structure._size = 256;
        acceleration_structure._target = EGPUBufferTarget::kRaytraceAS;
        CheckReject([&] { NormalizeLegacyBufferDesc(acceleration_structure); }, "AS ordinary UAV request rejects before native creation");
        acceleration_structure._is_create_uav = false;
        const auto normalized_as = NormalizeLegacyBufferDesc(acceleration_structure);
        Check(!normalized_as._is_create_uav, "acceleration structure cannot publish an ordinary typed UAV from legacy defaults");
        Check(normalized_as._is_create_srv, "acceleration structure retains its explicit AS SRV interpretation");
        const auto physical_as = RequireRhiBufferDesc(acceleration_structure);
        Check(RHI::HasAnyFlags(physical_as._usage, RHI::EBufferUsage::kAccelerationStructure), "AS allocation intent reaches the physical factory descriptor");
        Check(!RHI::HasAnyFlags(physical_as._usage, RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination),
              "fixed-state acceleration structure cannot advertise ordinary buffer copy permissions");
        for (const auto other : {EGPUBufferTarget::kVertex, EGPUBufferTarget::kIndex, EGPUBufferTarget::kStructured, EGPUBufferTarget::kRaw,
                                 EGPUBufferTarget::kAppend, EGPUBufferTarget::kCounter, EGPUBufferTarget::kIndirectArguments,
                                 EGPUBufferTarget::kConstant, EGPUBufferTarget::kCopySource, EGPUBufferTarget::kCopyDestination})
        {
            auto conflicting = acceleration_structure;
            conflicting._target |= other;
            conflicting._element_size = 16;
            conflicting._element_num = 16;
            CheckReject([&] { NormalizeLegacyBufferDesc(conflicting); }, "AS target cannot silently override ordinary buffer view/access interpretations");
        }
        BufferDesc typed;
        typed._target = EGPUBufferTarget::kNone;
        typed._flags = 0;
        typed._is_create_srv = true;
        typed._size = 16;
        typed._element_num = 4;
        typed._element_size = 4;
        typed._format = EALGFormat::kALGFormatR32_UINT;
        Check(NormalizeLegacyBufferDesc(typed)._element_num == 4, "typed format byte count exactly fills the requested range");
        typed._size = 15;
        CheckReject([&] { NormalizeLegacyBufferDesc(typed); }, "typed format byte footprint rather than authoring stride controls view bounds");
        typed._size = UINT32_MAX;
        typed._element_num = UINT32_MAX;
        typed._element_size = 1;
        CheckReject([&] { NormalizeLegacyBufferDesc(typed); }, "typed view multiplication cannot wrap below the requested resource size");
        typed._size = 16;
        typed._element_num = 1;
        typed._element_size = 1;
        typed._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        Check(NormalizeLegacyBufferDesc(typed)._element_num == 1, "typed view geometry uses actual format bytes independent of dormant stride");
        typed._size = 15;
        CheckReject([&] { NormalizeLegacyBufferDesc(typed); }, "float4 typed footprint cannot fit into a 15-byte physical resource");
    }

    struct ForcedCollisionHash
    {
        u64 operator()(const BufferDesc &) const { return 17; }
    };

    void CheckCanonicalLegacyPool()
    {
        const auto first = NormalizeLegacyBufferDesc(Structured(16, 4));
        const auto second = NormalizeLegacyBufferDesc(Structured(4, 16));
        Check(RHI::CanonicalBufferEqual(RequireRhiBufferDesc(first), RequireRhiBufferDesc(second)),
              "different default views may share physical allocation facts");
        Check(!(first == second), "legacy wrapper identity retains its default view interpretation until M9");
        THashableResourcePool<BufferDesc, int, ForcedCollisionHash> pool;
        const auto first_handle = pool.Add(first, std::make_shared<int>(1));
        Check(!pool.Get(first), "an active buffer pool lease cannot be reused");
        pool.Release(first_handle);
        Check(!pool.Get(second), "forced hash collision cannot reuse a different default structured stride");
        auto changed = first;
        changed._is_create_uav = false;
        Check(!pool.Get(changed), "forced hash collision cannot reuse a wrapper with different available views");
        auto equivalent = Structured(16, 4);
        Check(equivalent._size == 0, "pool fixture uses implicit-size input");
        const auto reused = pool.Get(NormalizeLegacyBufferDesc(equivalent));
        Check(reused && reused->_res == first_handle._res, "normalized implicit bytes reuse the matching explicit-size wrapper");
        Check(!pool.Get(first), "reused pool lease becomes unavailable again");
        const auto second_handle = pool.Add(second, std::make_shared<int>(2));
        pool.Release(second_handle);
        const auto second_reused = pool.Get(second);
        Check(second_reused && second_reused->_res == second_handle._res && *second_reused->_res == 2,
              "collision bucket selects the wrapper with the complete matching view key");
        BufferDesc typed;
        typed._target = EGPUBufferTarget::kNone;
        typed._size = 64;
        typed._element_size = 4;
        typed._element_num = 16;
        typed._format = EALGFormat::kALGFormatR32_UINT;
        typed = NormalizeLegacyBufferDesc(typed);
        const auto typed_handle = pool.Add(typed, std::make_shared<int>(3));
        pool.Release(typed_handle);
        auto float_typed = typed;
        float_typed._format = EALGFormat::kALGFormatR32_FLOAT;
        Check(RHI::CanonicalBufferEqual(RequireRhiBufferDesc(typed), RequireRhiBufferDesc(float_typed)),
              "typed integer and float interpretations have the same physical buffer description");
        Check(!pool.Get(float_typed), "forced hash collision cannot reuse a typed wrapper with a different integer/float view format");
        const auto typed_reused = pool.Get(typed);
        Check(typed_reused && typed_reused->_res == typed_handle._res, "typed pool lookup selects its exact format interpretation");
    }
}

int main()
{
    try
    {
        CheckLegacySizeAndConstants();
        CheckLegacyViewsAndCounter();
        CheckAccelerationStructureAndTypedGeometry();
        CheckCanonicalLegacyPool();
    }
    catch (const std::exception &error)
    {
        ++s_failures;
        std::cerr << "FAIL: unexpected exception: " << error.what() << '\n';
    }
    std::cout << "RhiBufferLegacySmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0 ? 0 : 1;
}
