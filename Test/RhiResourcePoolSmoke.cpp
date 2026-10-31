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

    void TestBufferHash()
    {
        Ailu::Render::BufferDesc first;
        first._size = 128u;
        auto second = first;
        second._size = 256u;
        const Ailu::Math::ALHash::Hasher<Ailu::Render::BufferDesc> hasher;
        Require(hasher(first) != hasher(second), "Buffer size must affect hash");
        second = first;
        second._target = Ailu::Render::EGPUBufferTarget::kStructured;
        Require(hasher(first) != hasher(second), "Buffer target must affect hash");
    }

    void TestBufferPool()
    {
        using namespace Ailu::Render;
        THashableResourcePool<BufferDesc, int, ConstantHasher<BufferDesc>> pool;
        BufferDesc first;
        first._size = 128u;
        auto second = first;
        second._size = 256u;
        auto first_handle = pool.Add(first, std::make_shared<int>(1));
        Require(!pool.Get(first).has_value(), "Active lease must not be reused");
        pool.Release(first_handle);
        Require(!pool.Get(second).has_value(), "Hash collision must not return a different buffer");
        second = first;
        second._target = EGPUBufferTarget::kStructured;
        Require(!pool.Get(second).has_value(), "Buffer target must match");
        second = first;
        second._is_create_uav = false;
        Require(!pool.Get(second).has_value(), "Buffer flags must match");
        auto reused = pool.Get(first);
        Require(reused.has_value() && reused->_res == first_handle._res, "Matching buffer must be reused");
    }

    void TestTexturePool()
    {
        using namespace Ailu::Render;
        THashableResourcePool<TextureDesc, int, ConstantHasher<TextureDesc>> pool;
        TextureDesc first;
        first._width = 128u;
        auto second = first;
        second._width = 256u;
        auto first_handle = pool.Add(first, std::make_shared<int>(1));
        pool.Release(first_handle);
        Require(!pool.Get(second).has_value(), "Hash collision must not return a different texture");
        second = first;
        second._format = Ailu::EALGFormat::kALGFormatR8G8B8A8_UNORM;
        Require(!pool.Get(second).has_value(), "Texture format must match");
        second = first;
        second._is_random_access = true;
        Require(!pool.Get(second).has_value(), "Texture usage flags must match");
        auto reused = pool.Get(first);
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
