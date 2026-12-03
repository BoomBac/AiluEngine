#include "RHI/Types/Buffer.h"
#include <array>
#include <iostream>
#include <unordered_map>

#if defined(__dxgiformat_h__) || defined(__d3d12_h__) || defined(_WINDOWS_)
#error Public RHI buffer headers must not import Windows graphics headers.
#endif

namespace
{
    using namespace Ailu::RHI;
    std::uint32_t s_checks = 0;
    std::uint32_t s_failures = 0;
    constexpr auto kMaxSize = std::numeric_limits<std::uint64_t>::max();

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (condition) return;
        ++s_failures;
        std::cerr << "FAIL: " << message << '\n';
    }

    void CheckMemoryAndUsage()
    {
        Check(ValidateBufferDesc({}) != nullptr, "default descriptor cannot allocate a zero-byte resource");
        BufferDesc desc{16, EBufferUsage::kNone, EMemoryUsage::kGpuOnly};
        Check(ValidateBufferDesc(desc) != nullptr, "creation requires explicit usage");
        const std::array permissions{EBufferUsage::kVertex, EBufferUsage::kIndex, EBufferUsage::kUniform, EBufferUsage::kShaderResource,
                                     EBufferUsage::kStorage, EBufferUsage::kIndirect, EBufferUsage::kCopySource,
                                     EBufferUsage::kCopyDestination, EBufferUsage::kAccelerationStructure};
        const std::array upload_legal{true, true, true, true, false, true, true, false, false};
        for (std::size_t i = 0; i < permissions.size(); ++i)
        {
            desc._usage = permissions[i];
            desc._memory = EMemoryUsage::kGpuOnly;
            Check(ValidateBufferDesc(desc) == nullptr, "GPU-only permits each declared creation role");
            desc._memory = EMemoryUsage::kCpuUpload;
            Check((ValidateBufferDesc(desc) == nullptr) == upload_legal[i], "upload resources expose GPU read roles only");
            desc._memory = EMemoryUsage::kCpuReadback;
            Check((ValidateBufferDesc(desc) == nullptr) == (i == 7), "readback resources expose copy destination only");
        }
        desc = {16, EBufferUsage::kVertex | EBufferUsage::kIndex | EBufferUsage::kShaderResource | EBufferUsage::kCopyDestination,
                EMemoryUsage::kGpuOnly};
        Check(ValidateBufferDesc(desc) == nullptr, "one physical resource supports multiple compatible view interpretations");
        desc = {16, EBufferUsage::kUniform | EBufferUsage::kCopySource, EMemoryUsage::kCpuUpload};
        Check(ValidateBufferDesc(desc) == nullptr, "persistent uniform upload may be a copy source");
        desc._usage |= EBufferUsage::kStorage;
        Check(ValidateBufferDesc(desc) != nullptr, "adding storage rejects an otherwise valid upload resource");
        desc = {16, EBufferUsage::kCopySource | EBufferUsage::kCopyDestination, EMemoryUsage::kCpuReadback};
        Check(ValidateBufferDesc(desc) != nullptr, "readback cannot silently gain a GPU-read role");
        desc = {16, EBufferUsage::kVertex, EMemoryUsage::kGpuOnly};
        for (std::uint32_t bit = 9; bit < 16; ++bit)
        {
            desc._usage = EBufferUsage::kVertex | static_cast<EBufferUsage>(1u << bit);
            Check(ValidateBufferDesc(desc) != nullptr, "unknown usage bits reject before normalization");
        }
        desc._usage = EBufferUsage::kVertex;
        for (const auto memory : {3u, 127u, 255u})
        {
            desc._memory = static_cast<EMemoryUsage>(memory);
            Check(ValidateBufferDesc(desc) != nullptr, "unknown memory classification rejects explicitly");
        }
    }

    void CheckRequestedAndAllocatedBytes()
    {
        BufferLimits limits;
        limits._uniform_alignment = 256;
        for (const auto size : {1ull, 255ull, 256ull, 257ull, 65536ull, 0xffffffffull, 0x100000000ull, 0x100000001ull})
        {
            BufferDesc desc{size, EBufferUsage::kUniform, EMemoryUsage::kCpuUpload};
            std::uint64_t allocated = 0;
            Check(TryGetBufferAllocationSize(desc, limits, allocated), "logical uniform sizes need not already be aligned");
            Check(allocated >= size && allocated - size < 256 && allocated % 256 == 0, "backend allocation rounds up exactly once");
            Check(desc._size == size, "padding never changes the physical descriptor's requested byte count");
            Check(ValidateBufferRange(desc, 0, size) == nullptr, "the exact requested uniform byte range remains accessible");
            Check(ValidateBufferRange(desc, size, 1) != nullptr, "allocation padding does not become a logical writable range");
            desc._usage = EBufferUsage::kVertex | EBufferUsage::kCopyDestination;
            desc._memory = EMemoryUsage::kGpuOnly;
            Check(TryGetBufferAllocationSize(desc, limits, allocated) && allocated == size, "non-uniform allocation has no uniform padding");
        }
        BufferDesc desc{kMaxSize, EBufferUsage::kCopySource, EMemoryUsage::kGpuOnly};
        std::uint64_t allocated = 123;
        Check(TryGetBufferAllocationSize(desc, limits, allocated) && allocated == kMaxSize, "all 64 requested size bits survive structural validation");
        desc._usage = EBufferUsage::kUniform;
        Check(!TryGetBufferAllocationSize(desc, limits, allocated) && allocated == 0, "overflowing alignment rejects and clears the output");
        desc._size = kMaxSize - 255;
        Check(TryGetBufferAllocationSize(desc, limits, allocated) && allocated == desc._size, "largest representable aligned uniform succeeds structurally");
        desc._size = kMaxSize - 254;
        Check(ValidateBufferDesc(desc, limits) != nullptr, "near-maximum uniform cannot wrap padding to zero");
        desc._size = 257;
        limits._max_size = 511;
        Check(ValidateBufferDesc(desc, limits) != nullptr, "device limit includes uniform padding");
        limits._max_size = 512;
        Check(TryGetBufferAllocationSize(desc, limits, allocated) && allocated == 512, "exact padded device boundary succeeds");
        desc._size = 513;
        Check(ValidateBufferDesc(desc, limits) != nullptr, "requested size beyond the device limit rejects");
        desc = {1, EBufferUsage::kVertex, EMemoryUsage::kGpuOnly};
        limits._max_size = 0;
        Check(ValidateBufferDesc(desc, limits) != nullptr, "zero device size limit rejects");
        limits = {};
        limits._uniform_alignment = 0;
        Check(ValidateBufferDesc(desc, limits) != nullptr, "zero device alignment rejects without a divide by zero");
        limits = {};
        desc._usage = EBufferUsage::kAccelerationStructure;
        Check(ValidateBufferDesc(desc, limits) == nullptr, "structural limits do not assume ray tracing is absent");
        limits._supports_acceleration_structure = false;
        Check(ValidateBufferDesc(desc, limits) != nullptr, "actual device capability gates acceleration structure allocation");
        limits = {};
        limits._uniform_alignment = 3;
        desc = {4, EBufferUsage::kUniform, EMemoryUsage::kCpuUpload};
        Check(TryGetBufferAllocationSize(desc, limits, allocated) && allocated == 6, "alignment helper does not assume a backend power-of-two constant");
    }

    void CheckRanges()
    {
        const BufferDesc desc{257, EBufferUsage::kCopySource | EBufferUsage::kCopyDestination, EMemoryUsage::kGpuOnly};
        Check(ValidateBufferRange(desc, 0, 257) == nullptr, "whole logical range succeeds");
        Check(ValidateBufferRange(desc, 256, 1) == nullptr, "last requested byte succeeds");
        Check(ValidateBufferRange(desc, 257, 1) != nullptr, "one-past-end start rejects");
        Check(ValidateBufferRange(desc, 258, 1) != nullptr, "offset beyond resource rejects");
        Check(ValidateBufferRange(desc, 0, 258) != nullptr, "oversized range rejects");
        Check(ValidateBufferRange(desc, 256, 2) != nullptr, "range crossing the end rejects");
        Check(ValidateBufferRange(desc, 0, 0) != nullptr, "zero-byte copy range rejects");
        Check(ValidateBufferRange(desc, 257, 0) != nullptr, "one-past-end empty range is not a copy");
        Check(ValidateBufferRange(desc, kMaxSize, 2) != nullptr, "wrapping offset plus size cannot pass a subtraction range check");
        Check(ValidateBufferRange(desc, 1, kMaxSize) != nullptr, "wrapping byte count cannot fit a small resource");
        const BufferDesc large{kMaxSize, EBufferUsage::kCopySource, EMemoryUsage::kGpuOnly};
        Check(ValidateBufferRange(large, 0, kMaxSize) == nullptr, "full-width 64-bit range succeeds");
        Check(ValidateBufferRange(large, kMaxSize - 1, 1) == nullptr, "last addressable byte at the 64-bit boundary succeeds");
        Check(ValidateBufferRange(large, kMaxSize - 1, 2) != nullptr, "range cannot overflow the 64-bit allocation boundary");
    }

    struct ForcedCollisionHash
    {
        std::size_t operator()(const BufferDesc &) const noexcept { return 0; }
    };

    void CheckCanonicalIdentity()
    {
        const BufferDesc base{257, EBufferUsage::kUniform, EMemoryUsage::kGpuOnly};
        auto changed = base;
        Check(CanonicalBufferEqual(base, changed) && CanonicalBufferHash(base) == CanonicalBufferHash(changed), "identical descriptors have stable identity");
        changed._size += 0x100000000ull;
        Check(!CanonicalBufferEqual(base, changed), "size identity includes bits above uint32");
        Check(CanonicalBufferHash(base) != CanonicalBufferHash(changed), "size hash includes bits above uint32");
        changed = base;
        changed._usage = EBufferUsage::kShaderResource;
        Check(!CanonicalBufferEqual(base, changed), "view usage permissions participate in physical resource identity");
        changed = base;
        changed._memory = EMemoryUsage::kCpuUpload;
        Check(!CanonicalBufferEqual(base, changed), "memory classification participates in physical resource identity");

        std::unordered_map<BufferDesc, std::uint32_t, ForcedCollisionHash, BufferDescEqual> pool;
        std::uint32_t next_value = 0;
        for (const auto size : {1ull, 255ull, 256ull, 257ull, 0x100000001ull})
            for (const auto usage : {EBufferUsage::kVertex, EBufferUsage::kUniform, EBufferUsage::kShaderResource})
                for (const auto memory : {EMemoryUsage::kGpuOnly, EMemoryUsage::kCpuUpload})
                    pool.emplace(BufferDesc{size, usage, memory}, ++next_value);
        Check(pool.size() == 30, "complete equal prevents forced hash collisions from aliasing physical buffers");
        next_value = 0;
        for (const auto size : {1ull, 255ull, 256ull, 257ull, 0x100000001ull})
            for (const auto usage : {EBufferUsage::kVertex, EBufferUsage::kUniform, EBufferUsage::kShaderResource})
                for (const auto memory : {EMemoryUsage::kGpuOnly, EMemoryUsage::kCpuUpload})
                {
                    const BufferDesc key{size, usage, memory};
                    Check(pool.at(key) == ++next_value, "each collided resource key returns its own allocation identity");
                    Check(BufferDescHash{}(key) == CanonicalBufferHash(key), "pool hash functor shares the canonical hash contract");
                }
    }
}

int main()
{
    Check(Hash::Fnv1a64Value(Hash::kFnv1a64OffsetBasis, std::uint32_t{0x01020304u}) == 0xb345225e3644edb5ull,
          "32-bit serialized FNV retains the pre-cleanup byte width and little-endian order");
    Check(Hash::Fnv1a64Value(Hash::kFnv1a64OffsetBasis, std::uint64_t{0x0102030405060708ull}) == 0x0c6d4496e17859d5ull,
          "64-bit serialized FNV retains the pre-cleanup byte width and little-endian order");
    Check(CanonicalBufferHash({16, EBufferUsage::kVertex, EMemoryUsage::kGpuOnly}) == 0x9d4ebdcac3c5b0d4ull,
          "canonical physical buffer key retains the pre-cleanup digest");
    CheckMemoryAndUsage();
    CheckRequestedAndAllocatedBytes();
    CheckRanges();
    CheckCanonicalIdentity();
    std::cout << "RhiBufferTypesSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0 ? 0 : 1;
}
