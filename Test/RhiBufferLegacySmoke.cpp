#include "Render/Buffer.h"
#include "Render/ResourcePool.h"
#include <iostream>
#include <stdexcept>

namespace Ailu::Render::FrameHelper
{
    u64 GetFrameCout() { return 1u; }
}

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    u32 s_checks = 0u;
    u32 s_failures = 0u;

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

    BufferDesc Structured(u32 stride = 16u, u32 count = 4u)
    {
        BufferDesc desc;
        desc._target = EGPUBufferTarget::kStructured;
        desc._element_size = stride;
        desc._element_num = count;
        return desc;
    }

    void CheckAuthoringAdapter()
    {
        CheckReject([] { MakeBufferCreateDesc({}); }, "zero bytes and zero inferred elements reject");
        auto implicit = Structured();
        auto explicit_size = implicit;
        explicit_size._size = 64u;
        const auto canonical = MakeBufferCreateDesc(implicit);
        Check(canonical._resource._size == 64u, "authoring element bytes are computed without narrowing");
        Check(CanonicalBufferCreateDescEqual(canonical, MakeBufferCreateDesc(explicit_size)),
              "implicit and explicit effective bytes share the canonical creation key");
        Check(CanonicalBufferCreateDescHash(canonical) == CanonicalBufferCreateDescHash(MakeBufferCreateDesc(explicit_size)),
              "canonical equivalent descriptors share a hash");

        implicit._element_num = 0x40000000u;
        implicit._element_size = 4u;
        CheckReject([&] { MakeBufferCreateDesc(implicit); }, "inferred four GiB cannot wrap to a small legacy byte range");
        implicit._element_num = UINT32_MAX;
        implicit._element_size = UINT32_MAX;
        CheckReject([&] { MakeBufferCreateDesc(implicit); }, "maximum element multiplication rejects without wrapping");
        implicit = Structured();
        implicit._flags |= 0x10u;
        CheckReject([&] { MakeBufferCreateDesc(implicit); }, "unknown authoring flags reject");
        implicit = Structured();
        implicit._target = static_cast<EGPUBufferTarget>(0x800);
        CheckReject([&] { MakeBufferCreateDesc(implicit); }, "unknown authoring targets reject");

        for (const auto size : {1u, 255u, 256u, 257u})
        {
            BufferDesc constant;
            constant._size = size;
            const auto desc = MakeBufferCreateDesc(constant);
            Check(desc._resource._size == size && desc._resource._memory == RHI::EMemoryUsage::kCpuUpload,
                  "constant authoring preserves logical bytes and selects upload memory");
            Check(RHI::HasAllFlags(desc._resource._usage, RHI::EBufferUsage::kUniform | RHI::EBufferUsage::kCopySource),
                  "constant creation has uniform and source permissions");
            Check(!RHI::HasAnyFlags(desc._resource._usage, RHI::EBufferUsage::kStorage | RHI::EBufferUsage::kCopyDestination) &&
                      !desc._default_views._srv && !desc._default_views._uav,
                  "constant authoring does not create unsupported GPU writable views");
            GPUBuffer buffer(desc);
            Check(buffer.GetRequestedSize() == size && !buffer.IsRandomAccess(), "frontend stores the canonical physical requirements");
            CheckReject([&] { buffer.SetData(nullptr, 1u); }, "null upload source rejects before staging allocation");
        }

        BufferDesc conflicting;
        conflicting._size = 16u;
        conflicting._target = EGPUBufferTarget::kConstant | EGPUBufferTarget::kStructured;
        CheckReject([&] { MakeBufferCreateDesc(conflicting); }, "constant authoring cannot combine another target");
        RHI::BufferDesc large{0x100000001ull, RHI::EBufferUsage::kCopySource, RHI::EMemoryUsage::kGpuOnly};
        GPUBuffer physical(large);
        Check(physical.GetRequestedSize() == large._size, "physical creation preserves sizes above u32");
        CheckReject([&] { physical.SetData(nullptr, 0u); }, "GPU-only without copy destination rejects upload");
    }

    void CheckAuthoringViews()
    {
        for (const u32 stride : {4u, 16u, 64u, 2048u})
        {
            const auto desc = MakeBufferCreateDesc(Structured(stride));
            Check(desc._resource._size == stride * 4u && desc._resource._memory == RHI::EMemoryUsage::kGpuOnly,
                  "structured element shape does not determine allocation memory");
            Check(desc._default_views._srv && desc._default_views._srv->_mode == RHI::EBufferViewMode::kStructured &&
                      desc._default_views._srv->_stride == stride,
                  "structured SRV policy carries its exact stride");
        }
        for (const u32 stride : {0u, 1u, 2u, 3u, 5u, 2049u, 2052u})
        {
            auto desc = Structured(stride);
            desc._size = 16384u;
            CheckReject([&] { MakeBufferCreateDesc(desc); }, "unsupported structured stride is rejected at the authoring boundary");
        }
        auto desc = Structured();
        desc._element_num = 0u;
        desc._size = 64u;
        CheckReject([&] { MakeBufferCreateDesc(desc); }, "zero structured count is rejected");
        desc = Structured();
        desc._size = 63u;
        CheckReject([&] { MakeBufferCreateDesc(desc); }, "structured view cannot exceed resource bytes");
        desc = Structured();
        desc._is_random_write = false;
        const auto read_only = MakeBufferCreateDesc(desc);
        Check(!read_only._default_views._uav && !RHI::HasAnyFlags(read_only._resource._usage, RHI::EBufferUsage::kStorage),
              "read-only structured authoring omits writable default view and usage");
        desc = Structured();
        desc._target |= EGPUBufferTarget::kRaw;
        CheckReject([&] { MakeBufferCreateDesc(desc); }, "raw and structured view modes cannot be combined");

        desc = {};
        desc._target = EGPUBufferTarget::kRaw;
        desc._size = 16u;
        const auto raw = MakeBufferCreateDesc(desc);
        Check(raw._default_views._srv && raw._default_views._srv->_mode == RHI::EBufferViewMode::kRaw &&
                  raw._default_views._srv->_size == 16u,
              "raw default view spans resource bytes");
        desc._size = 15u;
        CheckReject([&] { MakeBufferCreateDesc(desc); }, "raw resource bytes require dword alignment");
        desc._size = 16u;
        desc._target |= EGPUBufferTarget::kCounter;
        CheckReject([&] { MakeBufferCreateDesc(desc); }, "raw views cannot request structured UAV counters");

        for (const auto target : {EGPUBufferTarget::kAppend, EGPUBufferTarget::kCounter, EGPUBufferTarget::kIndirectArguments})
        {
            desc = Structured();
            desc._target = target;
            desc._flags = 0u;
            const auto counter = MakeBufferCreateDesc(desc);
            Check(counter._default_views._create_counter && counter._default_views._uav &&
                      counter._default_views._uav->_mode == RHI::EBufferViewMode::kStructured,
                  "append and indirect authoring produce an explicit owner counter policy");
            Check(counter._resource._size == 64u && RHI::HasAnyFlags(counter._resource._usage, RHI::EBufferUsage::kStorage),
                  "counter allocation is separate from the main physical resource");
        }

        desc = {};
        desc._target = EGPUBufferTarget::kNone;
        desc._size = 16u;
        desc._element_num = 4u;
        desc._element_size = 4u;
        desc._format = EALGFormat::kALGFormatR32_UINT;
        const auto typed = MakeBufferCreateDesc(desc);
        Check(typed._default_views._srv && typed._default_views._srv->_mode == RHI::EBufferViewMode::kTyped &&
                  typed._default_views._srv->_size == 16u,
              "typed view size follows its format footprint");
        desc._element_num = 5u;
        CheckReject([&] { MakeBufferCreateDesc(desc); }, "typed count must fit its physical bytes");
        desc._element_num = 0u;
        CheckReject([&] { MakeBufferCreateDesc(desc); }, "zero typed count rejects");
        desc._element_num = 1u;
        for (const auto format : {EALGFormat::kALGFormatUNKOWN, EALGFormat::kALGFormatR32_TYPELESS, EALGFormat::kALGFormatD32_FLOAT,
                                  EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB, EALGFormat::kALGFormatBC1_UNORM})
        {
            desc._format = format;
            CheckReject([&] { MakeBufferCreateDesc(desc); }, "invalid typed formats reject at the authoring boundary");
        }
    }

    void CheckCanonicalCreationKey()
    {
        auto first = MakeBufferCreateDesc(Structured(16u, 4u));
        auto equal_physical_different_view = MakeBufferCreateDesc(Structured(4u, 16u));
        Check(RHI::CanonicalBufferEqual(first._resource, equal_physical_different_view._resource),
              "different default views may share physical allocation facts");
        Check(!CanonicalBufferCreateDescEqual(first, equal_physical_different_view),
              "complete creation identity includes structured view geometry");

        auto dormant_flags = Structured();
        dormant_flags._is_random_write = false;
        auto same_dormant_flags = dormant_flags;
        same_dormant_flags._is_create_uav = false;
        same_dormant_flags._is_readable = true;
        const auto canonical_dormant = MakeBufferCreateDesc(dormant_flags);
        const auto equivalent_dormant = MakeBufferCreateDesc(same_dormant_flags);
        Check(CanonicalBufferCreateDescEqual(canonical_dormant, equivalent_dormant) &&
                  CanonicalBufferCreateDescHash(canonical_dormant) == CanonicalBufferCreateDescHash(equivalent_dormant),
              "ignored dormant authoring flags collapse to the same effective creation key");

        auto typed_uint_authoring = BufferDesc{};
        typed_uint_authoring._target = EGPUBufferTarget::kNone;
        typed_uint_authoring._size = 64u;
        typed_uint_authoring._element_num = 16u;
        typed_uint_authoring._element_size = 4u;
        typed_uint_authoring._format = EALGFormat::kALGFormatR32_UINT;
        const auto typed_uint = MakeBufferCreateDesc(typed_uint_authoring);
        typed_uint_authoring._format = EALGFormat::kALGFormatR32_FLOAT;
        const auto typed_float = MakeBufferCreateDesc(typed_uint_authoring);
        Check(RHI::CanonicalBufferEqual(typed_uint._resource, typed_float._resource) &&
                  !CanonicalBufferCreateDescEqual(typed_uint, typed_float),
              "typed integer and float views have equal physical identity but different complete creation identity");

        auto stride_policy = first;
        stride_policy._upload_stride = 4u;
        Check(!CanonicalBufferCreateDescEqual(first, stride_policy), "upload compatibility stride participates in the creation key");
        auto counter_policy = MakeBufferCreateDesc(Structured());
        counter_policy._default_views._create_counter = true;
        Check(!ValidateBufferCreateDesc(counter_policy), "valid explicit structured UAV counter policy is supported");
        Check(!CanonicalBufferCreateDescEqual(MakeBufferCreateDesc(Structured()), counter_policy),
              "counter owner policy participates in the creation key");

        auto malformed = counter_policy;
        malformed._default_views._uav->_counter = {1u, 1u, 0u};
        Check(ValidateBufferCreateDesc(malformed) != nullptr, "pool key cannot embed native counter identities");
        malformed = counter_policy;
        malformed._default_views._uav->_mode = RHI::EBufferViewMode::kTyped;
        Check(ValidateBufferCreateDesc(malformed) != nullptr, "counter policy requires a structured storage view");
        malformed = MakeBufferCreateDesc(Structured());
        malformed._default_views._srv->_type = RHI::EBufferViewType::kStorage;
        Check(ValidateBufferCreateDesc(malformed) != nullptr, "SRV slot must contain a shader resource view");

        struct ForcedHash { u64 operator()(const BufferCreateDesc &) const { return 17u; } };
        THashableResourcePool<BufferCreateDesc, int, ForcedHash, BufferCreateDescEqual> pool;
        const auto first_handle = pool.Add(first, std::make_shared<int>(1));
        pool.Release(first_handle);
        Check(!pool.Get(equal_physical_different_view), "pool checks complete view policy after a hash collision");
        const auto reused = pool.Get(first);
        Check(reused && reused->_res == first_handle._res, "pool returns only the exact effective creation key");
    }
}

int main()
{
    CheckAuthoringAdapter();
    CheckAuthoringViews();
    CheckCanonicalCreationKey();
    std::cout << "RhiBufferLegacySmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return s_failures == 0u ? 0 : 1;
}
