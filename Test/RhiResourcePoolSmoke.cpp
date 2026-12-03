#include "Render/Buffer.h"
#include "Render/ResourcePool.h"
#include "Render/Texture.h"
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace Ailu::Render::FrameHelper
{
    u64 GetFrameCout() { return 1u; }
}// namespace Ailu::Render::FrameHelper

namespace
{
    template<typename T>
    struct ConstantHasher
    {
        Ailu::u64 operator()(const T &) const { return 1u; }
    };

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    Ailu::Render::BufferDesc StructuredBuffer(Ailu::u32 stride, Ailu::u32 count)
    {
        using namespace Ailu::Render;
        BufferDesc desc;
        desc._size = stride * count;
        desc._element_size = stride;
        desc._element_num = count;
        desc._target = EGPUBufferTarget::kStructured;
        return desc;
    }

    void TestBufferHash()
    {
        using namespace Ailu::Render;
        const auto first = MakeBufferCreateDesc(StructuredBuffer(16u, 8u));
        const auto equal = MakeBufferCreateDesc(StructuredBuffer(16u, 8u));
        const BufferCreateDescHash hasher;
        const BufferCreateDescEqual equaler;
        Require(equaler(first, equal), "Equal physical/view buffer requests compare equal");
        Require(hasher(first) == hasher(equal), "Equal physical/view buffer requests have equal hashes");
    }

    void TestBufferPool()
    {
        using namespace Ailu::Render;
        THashableResourcePool<BufferCreateDesc, int, ConstantHasher<BufferCreateDesc>, BufferCreateDescEqual> pool;
        auto first = MakeBufferCreateDesc(StructuredBuffer(16u, 8u));
        auto different_physical = MakeBufferCreateDesc(StructuredBuffer(16u, 16u));
        auto first_handle = pool.Add(first, std::make_shared<int>(1));
        Require(!pool.Get(first).has_value(), "Active lease must not be reused");
        pool.Release(first_handle);
        Require(!pool.Get(different_physical).has_value(), "Hash collision must not return a different physical buffer");

        const auto different_stride = MakeBufferCreateDesc(StructuredBuffer(4u, 32u));
        Require(Ailu::RHI::CanonicalBufferEqual(first._resource, different_stride._resource),
                "Structured requests can share physical allocation facts despite different view strides");
        Require(!BufferCreateDescEqual{}(first, different_stride), "Structured stride belongs to the canonical creation request");
        Require(!pool.Get(different_stride).has_value(), "Hash collision cannot reuse an incompatible structured view");

        auto typed_uint_authoring = StructuredBuffer(4u, 32u);
        typed_uint_authoring._target = EGPUBufferTarget::kNone;
        typed_uint_authoring._format = Ailu::EALGFormat::kALGFormatR32_UINT;
        auto typed_float_authoring = typed_uint_authoring;
        typed_float_authoring._format = Ailu::EALGFormat::kALGFormatR32_FLOAT;
        const auto typed_uint = MakeBufferCreateDesc(typed_uint_authoring);
        const auto typed_float = MakeBufferCreateDesc(typed_float_authoring);
        Require(Ailu::RHI::CanonicalBufferEqual(typed_uint._resource, typed_float._resource),
                "Typed formats do not change physical buffer identity");
        Require(!pool.Get(typed_uint).has_value(), "Hash collision cannot substitute a typed integer view for structured storage");

        auto raw_authoring = StructuredBuffer(4u, 32u);
        raw_authoring._target = EGPUBufferTarget::kRaw;
        const auto raw = MakeBufferCreateDesc(raw_authoring);
        Require(Ailu::RHI::CanonicalBufferEqual(first._resource, raw._resource), "Raw and structured buffers may share physical allocation facts");
        Require(!pool.Get(raw).has_value(), "Hash collision cannot substitute a raw view for a structured view");

        auto append_authoring = StructuredBuffer(4u, 32u);
        append_authoring._target = EGPUBufferTarget::kAppend;
        const auto append = MakeBufferCreateDesc(append_authoring);
        auto plain_structured_authoring = append_authoring;
        plain_structured_authoring._target = EGPUBufferTarget::kStructured;
        const auto plain_structured = MakeBufferCreateDesc(plain_structured_authoring);
        Require(Ailu::RHI::CanonicalBufferEqual(append._resource, plain_structured._resource),
                "Counter policy is separate from the physical buffer allocation");
        Require(!BufferCreateDescEqual{}(append, plain_structured), "Implicit counter policy belongs to the canonical creation request");
        Require(!pool.Get(append).has_value(), "Hash collision cannot reuse a counter buffer without its counter owner state");

        auto typed_stride_a_authoring = typed_uint_authoring;
        typed_stride_a_authoring._element_size = 4u;
        auto typed_stride_b_authoring = typed_stride_a_authoring;
        typed_stride_b_authoring._element_size = 8u;
        const auto typed_stride_a = MakeBufferCreateDesc(typed_stride_a_authoring);
        const auto typed_stride_b = MakeBufferCreateDesc(typed_stride_b_authoring);
        Require(Ailu::RHI::CanonicalBufferViewEqual(*typed_stride_a._default_views._srv, *typed_stride_b._default_views._srv),
                "Dormant authoring stride does not alter a typed view");
        Require(!BufferCreateDescEqual{}(typed_stride_a, typed_stride_b), "Upload element stride remains part of wrapper creation identity");

        auto reused = pool.Get(first);
        Require(reused.has_value() && reused->_res == first_handle._res, "Matching buffer must be reused");
    }

    void TestTexturePool()
    {
        using namespace Ailu::Render;
        THashableResourcePool<TexturePoolKey, int, ConstantHasher<TexturePoolKey>, TexturePoolKeyEqual> pool;
        TextureDesc first;
        first._width = 128u;
        first._height = 64u;
        first._format = Ailu::EALGFormat::kALGFormatR8G8B8A8_UNORM;
        const auto first_request = MakeTextureCreateDesc(first);
        auto different_extent_authoring = first;
        different_extent_authoring._width = 256u;
        const auto different_extent = MakeTextureCreateDesc(different_extent_authoring);
        auto first_handle = pool.Add(first_request._key, std::make_shared<int>(1));
        pool.Release(first_handle);
        Require(!pool.Get(different_extent._key).has_value(), "Hash collision must not return a different physical texture");

        auto different_format_authoring = first;
        different_format_authoring._format = Ailu::EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB;
        const auto different_format = MakeTextureCreateDesc(different_format_authoring);
        Require(!pool.Get(different_format._key).has_value(), "Texture format must match");
        auto different_usage_authoring = first;
        different_usage_authoring._is_random_access = true;
        const auto different_usage = MakeTextureCreateDesc(different_usage_authoring);
        Require(!pool.Get(different_usage._key).has_value(), "Texture usage flags must match");

        auto array_authoring = first;
        array_authoring._dimension = ETextureDimension::kTex2DArray;
        array_authoring._array_size = 1u;
        const auto single_layer_array = MakeTextureCreateDesc(array_authoring);
        Require(Ailu::RHI::CanonicalTextureEqual(first_request._key._resource, single_layer_array._key._resource),
                "Ordinary 2D and single-layer array share the same physical texture facts");
        Require(!TexturePoolKeyEqual{}(first_request._key, single_layer_array._key),
                "Single-layer array view topology remains part of the pool key");
        Require(!pool.Get(single_layer_array._key).has_value(), "Hash collision cannot substitute a 2D SRV for a 2D-array SRV");
        const auto array_view = DefaultTextureViewDesc(single_layer_array._key);
        Require(array_view._dimension == Ailu::RHI::ETextureViewDimension::k2DArray,
                "Single-layer array creation request preserves its array view dimension");

        auto cube_authoring = first;
        cube_authoring._width = cube_authoring._height = 16u;
        cube_authoring._dimension = ETextureDimension::kCube;
        const auto cube = MakeTextureCreateDesc(cube_authoring);
        auto cube_array_authoring = cube_authoring;
        cube_array_authoring._dimension = ETextureDimension::kCubeArray;
        cube_array_authoring._array_size = 1u;
        const auto single_cube_array = MakeTextureCreateDesc(cube_array_authoring);
        Require(Ailu::RHI::CanonicalTextureEqual(cube._key._resource, single_cube_array._key._resource),
                "Single cube and single-cube array share physical texture facts");
        Require(!TexturePoolKeyEqual{}(cube._key, single_cube_array._key), "Single-cube array topology remains part of the pool key");
        const auto cube_array_view = DefaultTextureViewDesc(single_cube_array._key);
        Require(cube_array_view._dimension == Ailu::RHI::ETextureViewDimension::kCubeArray,
                "Single-cube array creation request preserves its CubeArray view dimension");

        auto changed_lease_authoring = first;
        changed_lease_authoring._is_readable = !first._is_readable;
        changed_lease_authoring._load = ELoadStoreAction::kNotCare;
        changed_lease_authoring._clear_color = Ailu::Vector4f(.125f, .25f, .5f, 1.f);
        const auto changed_lease = MakeTextureCreateDesc(changed_lease_authoring);
        Require(TexturePoolKeyEqual{}(first_request._key, changed_lease._key),
                "Readability and attachment values remain lease metadata rather than physical pool identity");
        Require(!TextureCreateDescEqual(first_request, changed_lease),
                "Complete texture requests retain changed per-lease policy for graph redeclaration checks");
        auto lease_reused = pool.Get(changed_lease._key);
        Require(lease_reused.has_value() && lease_reused->_res == first_handle._res,
                "Changed readability/attachment metadata can reuse the matching physical pool entry");
        pool.Release(*lease_reused);

        auto reused = pool.Get(first_request._key);
        Require(reused.has_value() && reused->_res == first_handle._res, "Matching texture must be reused");
    }
}// namespace

int main(int argc, char **argv)
{
    try
    {
        Require(argc == 2, "Usage: RhiResourcePoolSmoke [buffer-hash|buffer-pool|texture-pool]");
        const std::string_view test_case = argv[1];
        if (test_case == "buffer-hash") TestBufferHash();
        else if (test_case == "buffer-pool")
            TestBufferPool();
        else if (test_case == "texture-pool")
            TestTexturePool();
        else
            throw std::runtime_error("Unknown case");
        std::cout << "PASS " << test_case << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
