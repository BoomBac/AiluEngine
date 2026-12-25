#include "Render/Shader.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "Render/ShaderNameRegistry.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/LightTransport/CpuTextureSnapshotAdapter.h"
#include "Render/LightTransport/CpuTraceSceneAdapter.h"
#include "Render/LightTransport/CpuTransportSceneAccess.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Render/EnvironmentRuntimeData.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/TransformSystem.h"

#include <cmath>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    using namespace Ailu::ECS;
    using namespace Ailu::SceneManagement;
    namespace LT = Ailu::Render::LightTransport;
    using EngineMaterial = Ailu::Render::Material;

    u32 s_checks = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    bool Near(float actual, float expected, float tolerance = 2e-5f)
    {
        return std::isfinite(actual) && std::abs(actual - expected) <= tolerance;
    }

    void CheckColor(Vector4f actual, Vector4f expected, const char *message)
    {
        Require(Near(actual.x, expected.x) && Near(actual.y, expected.y) && Near(actual.z, expected.z) && Near(actual.w, expected.w), message);
    }

    TextureDesc MakeDesc(u16 width, u16 height, EALGFormat format, u16 mips = 1u)
    {
        TextureDesc desc;
        desc._width = width;
        desc._height = height;
        desc._format = format;
        desc._mip_num = mips;
        desc._is_linear = true;
        return desc;
    }

    void FillMip(Texture2D &texture, u16 mip, Color value)
    {
        const auto [width, height] = Texture::CalculateMipSize(texture.Width(), texture.Height(), mip);
        for (u16 y = 0u; y < height; ++y)
            for (u16 x = 0u; x < width; ++x)
                texture.SetPixel(x, y, value, mip);
    }

    void TestOwnedMipsAndFormats()
    {
        String error;
        LT::CpuTextureSnapshot snapshot;
        Texture2D floating(MakeDesc(4u, 4u, EALGFormat::kALGFormatR32G32B32A32_FLOAT, 3u));
        FillMip(floating, 0u, {1.0f, 2.0f, 3.0f, 0.25f});
        Require(!LT::BuildCpuTextureSnapshot(floating, snapshot, error) && !error.empty(), "unfilled lower mips must fail extraction");
        FillMip(floating, 1u, {4.0f, 5.0f, 6.0f, 0.5f});
        FillMip(floating, 2u, {7.0f, 8.0f, 9.0f, 0.75f});
        Require(LT::BuildCpuTextureSnapshot(floating, snapshot, error), error.c_str());
        Require(snapshot._mips.size() == 3u && snapshot._mips[1]._width == 2u && snapshot._mips[2]._height == 1u,
                "regular CPU mip dimensions were not preserved");
        Require(snapshot._sampled_channels == 4u && !snapshot._alpha_only && !snapshot._is_srgb,
                "float view snapshot metadata differs from source format");
        CheckColor(snapshot._mips[0]._texels[0], {1.0f, 2.0f, 3.0f, 0.25f}, "float HDR values changed during extraction");
        CheckColor(snapshot._mips[2]._texels[0], {7.0f, 8.0f, 9.0f, 0.75f}, "last mip values changed during extraction");
        floating.SetPixel(0u, 0u, Color::kZero, 0u);
        CheckColor(snapshot._mips[0]._texels[0], {1.0f, 2.0f, 3.0f, 0.25f}, "snapshot retained mutable texture pixels");
        floating.SetPixel(0u, 0u, {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 1.0f}, 0u);
        Require(!LT::BuildCpuTextureSnapshot(floating, snapshot, error), "non-finite decoded source must fail extraction");
        CheckColor(snapshot._mips[0]._texels[0], {1.0f, 2.0f, 3.0f, 0.25f}, "failed extraction changed previously committed snapshot");

        Texture2D srgb(MakeDesc(2u, 2u, EALGFormat::kALGFormatR8G8B8A8_UNORM_SRGB));
        FillMip(srgb, 0u, {128.0f / 255.0f, 64.0f / 255.0f, 1.0f, 128.0f / 255.0f});
        srgb.sRGB(false); // The resolved source view format owns the decode contract.
        Require(LT::BuildCpuTextureSnapshot(srgb, snapshot, error), error.c_str());
        Require(snapshot._is_srgb && snapshot._sampled_channels == 4u && !snapshot._alpha_only,
                "sRGB resolved format metadata was lost");
        CheckColor(snapshot._mips[0]._texels[0], {0.2158605f, 0.05126946f, 1.0f, 128.0f / 255.0f}, "sRGB RGB/linear-alpha decode differs");
        Texture2D linear(MakeDesc(1u, 1u, EALGFormat::kALGFormatR8G8B8A8_UNORM));
        linear.SetPixel(0u, 0u, {128.0f / 255.0f, 64.0f / 255.0f, 1.0f, 128.0f / 255.0f}, 0u);
        linear.sRGB(true);
        Require(LT::BuildCpuTextureSnapshot(linear, snapshot, error), error.c_str());
        Require(!snapshot._is_srgb, "linear resolved format metadata followed the mutable sRGB authoring flag");
        CheckColor(snapshot._mips[0]._texels[0], {128.0f / 255.0f, 64.0f / 255.0f, 1.0f, 128.0f / 255.0f}, "linear view was incorrectly sRGB decoded");
        Texture2D red(MakeDesc(1u, 1u, EALGFormat::kALGFormatR32_FLOAT));
        red.SetPixel(0u, 0u, {0.25f, 0.7f, 0.8f, 0.9f}, 0u);
        Require(LT::BuildCpuTextureSnapshot(red, snapshot, error), error.c_str());
        Require(snapshot._sampled_channels == 1u && !snapshot._alpha_only && !snapshot._is_srgb,
                "R-only source channel metadata was lost");
        CheckColor(snapshot._mips[0]._texels[0], {0.25f, 0.0f, 0.0f, 1.0f}, "R view missing channels must use shader 0/1 expansion");
        Texture2D alpha(MakeDesc(1u, 1u, EALGFormat::kALGFormatA8_UNORM));
        alpha.SetImportedPixelData({128u}, {{0u, 1u}});
        Require(LT::BuildCpuTextureSnapshot(alpha, snapshot, error), error.c_str());
        Require(snapshot._sampled_channels == 1u && snapshot._alpha_only && !snapshot._is_srgb, "alpha-only source metadata was lost");
        CheckColor(snapshot._mips[0]._texels[0], {0.0f, 0.0f, 0.0f, 128.0f / 255.0f}, "alpha-only shader channel expansion differs");
        Texture2D bgra(MakeDesc(1u, 1u, EALGFormat::kALGFormatB8G8R8A8_UNORM));
        bgra.SetPixel(0u, 0u, {1.0f, 0.0f, 64.0f / 255.0f, 128.0f / 255.0f}, 0u);
        Require(LT::BuildCpuTextureSnapshot(bgra, snapshot, error), error.c_str());
        CheckColor(snapshot._mips[0]._texels[0], {1.0f, 0.0f, 64.0f / 255.0f, 128.0f / 255.0f}, "BGRA channel order differs");
        Texture2D unsupported(MakeDesc(1u, 1u, EALGFormat::kALGFormatR8_UINT));
        Require(!LT::BuildCpuTextureSnapshot(unsupported, snapshot, error), "integer shader view was accepted as a float4 material texture");
    }

    void TestImportedBacking()
    {
        String error;
        LT::CpuTextureSnapshot snapshot;
        Texture2D imported(MakeDesc(2u, 2u, EALGFormat::kALGFormatR8G8B8A8_UNORM, 2u));
        HeapVector<u8, EMemoryTag::kResource> bytes{42u, 43u, 44u, 45u}; // Prefix verifies that explicit source offsets are honored.
        for (u32 index = 0u; index < 4u; ++index)
            bytes.insert(bytes.end(), {255u, 0u, 0u, 128u});
        bytes.insert(bytes.end(), {0u, 255u, 0u, 64u});
        imported.SetImportedPixelData(bytes, {{4u, 16u}, {20u, 4u}});
        Require(LT::BuildCpuTextureSnapshot(imported, snapshot, error), error.c_str());
        Require(snapshot._mips.size() == 2u, "imported explicit mip payload count changed");
        CheckColor(snapshot._mips[0]._texels[3], {1.0f, 0.0f, 0.0f, 128.0f / 255.0f}, "imported mip0 explicit range differs");
        CheckColor(snapshot._mips[1]._texels[0], {0.0f, 1.0f, 0.0f, 64.0f / 255.0f}, "imported mip1 explicit range differs");
        Require(imported.GetPixelData(0u) == imported.ImportedPixelData().data() + 4u &&
                    imported.GetPixelData(1u) == imported.ImportedPixelData().data() + 20u,
                "raw imported mip access must select the same canonical upload bytes and explicit offsets");
        const auto sampled = imported.GetPixel(1u, 1u);
        CheckColor({sampled.r, sampled.g, sampled.b, sampled.a}, {1.0f, 0.0f, 0.0f, 128.0f / 255.0f},
                   "direct imported pixel sampling must read source bytes rather than the constructor shadow");
        imported.SetPixel(0u, 0u, {0.0f, 0.0f, 1.0f, 1.0f}, 0u);
        std::array<u8, 8u> replacement{9u, 8u, 7u, 6u, 255u, 255u, 0u, 255u};
        imported.SetPixelData(replacement.data(), 1u, 4u);
        Require(LT::BuildCpuTextureSnapshot(imported, snapshot, error), error.c_str());
        CheckColor(snapshot._mips[0]._texels[0], {0.0f, 0.0f, 1.0f, 1.0f}, "SetPixel must update the imported upload backing");
        CheckColor(snapshot._mips[1]._texels[0], {1.0f, 1.0f, 0.0f, 1.0f}, "SetPixelData must update the selected imported mip");
        Require(imported.ImportedPixelData()[0] == 42u && imported.ImportedPixelData()[3] == 45u,
                "imported pixel writes must not change bytes outside explicit subresource ranges");
        imported.ReCreate(MakeDesc(2u, 2u, EALGFormat::kALGFormatR8G8B8A8_UNORM, 2u));
        Require(LT::BuildCpuTextureSnapshot(imported, snapshot, error), error.c_str());
        CheckColor(snapshot._mips[0]._texels[0], {0.0f, 0.0f, 1.0f, 1.0f}, "ReCreate must retain modified canonical imported mip zero");
        CheckColor(snapshot._mips[1]._texels[0], {1.0f, 1.0f, 0.0f, 1.0f}, "ReCreate must retain the complete imported mip chain");

        Texture2D large(MakeDesc(256u, 256u, EALGFormat::kALGFormatR8G8B8A8_UNORM, 2u));
        constexpr size_t kBaseBytes = 256u * 256u * 4u, kMipBytes = 128u * 128u * 4u;
        HeapVector<u8, EMemoryTag::kResource> large_bytes(kBaseBytes + kMipBytes, 127u);
        large.SetImportedPixelData(std::move(large_bytes), {{0u, kBaseBytes}, {kBaseBytes, kMipBytes}});
        const auto cpu_payload = large.GetCpuPayloadUsage();
        Require(!large.Readble() && cpu_payload._available && cpu_payload._used_bytes >= kBaseBytes + kMipBytes &&
                    cpu_payload._used_bytes < kBaseBytes + kMipBytes + 1024u,
                "unreadable imported texture retains one canonical CPU payload plus bounded bookkeeping, without duplicate mip shadows");

        Texture2D bc1(MakeDesc(4u, 4u, EALGFormat::kALGFormatBC1_UNORM));
        bc1.SetImportedPixelData({0x00u, 0xf8u, 0xe0u, 0x07u, 0u, 0u, 0u, 0u}, {{0u, 8u}});
        Require(LT::BuildCpuTextureSnapshot(bc1, snapshot, error), error.c_str());
        Require(snapshot._mips[0]._texels.size() == 16u, "BC1 snapshot did not decode the full 4x4 block");
        for (const auto &texel : snapshot._mips[0]._texels)
            CheckColor(texel, {1.0f, 0.0f, 0.0f, 1.0f}, "BC1 565 red endpoint oracle differs");
        bool compressed_write_rejected = false;
        try
        {
            bc1.SetPixel(0u, 0u, {1.0f, 1.0f, 1.0f, 1.0f}, 0u);
        }
        catch (const std::invalid_argument &)
        {
            compressed_write_rejected = true;
        }
        Require(compressed_write_rejected, "compressed imported backing must reject per-pixel writes");
        Texture2D bc5(MakeDesc(4u, 4u, EALGFormat::kALGFormatBC5_UNORM));
        bc5.SetImportedPixelData({128u, 128u, 0u, 0u, 0u, 0u, 0u, 0u, 64u, 64u, 0u, 0u, 0u, 0u, 0u, 0u}, {{0u, 16u}});
        Require(LT::BuildCpuTextureSnapshot(bc5, snapshot, error), error.c_str());
        Require(snapshot._sampled_channels == 2u && !snapshot._alpha_only && !snapshot._is_srgb,
                "BC5 source channel metadata was lost");
        CheckColor(snapshot._mips[0]._texels[0], {128.0f / 255.0f, 64.0f / 255.0f, 0.0f, 1.0f}, "BC5 channel endpoint/expansion oracle differs");
    }

    void TestCubeMapSnapshot()
    {
        String error;
        LT::CpuEnvironmentSnapshot snapshot;
        CubeMap cubemap(2u, false, ETextureFormat::kRGBAFloat);
        for (u32 face = 1u; face <= 6u; ++face)
            for (u16 y = 0u; y < 2u; ++y)
                for (u16 x = 0u; x < 2u; ++x)
                    cubemap.SetPixel(static_cast<ECubemapFace>(face), x, y,
                                     {float(face), float(x), float(y), 1.0f}, 0u);
        Require(LT::BuildCpuEnvironmentSnapshot(cubemap, snapshot, error, 2u, 0.25f, 1.5f), error.c_str());
        Require(snapshot._faces[0]._width == 2u && snapshot._faces[5]._texels.size() == 4u,
                "real CubeMap CPU backing did not preserve all six faces");
        CheckColor(snapshot._faces[0]._texels[0], {1.0f, 0.0f, 0.0f, 1.0f}, "CubeMap +X source texel differs");
        CheckColor(snapshot._faces[5]._texels[3], {6.0f, 1.0f, 1.0f, 1.0f}, "CubeMap -Z source texel differs");

        CubeMap missing_face(2u, false, ETextureFormat::kRGBAFloat);
        for (u32 face = 1u; face < 6u; ++face)
            for (u16 y = 0u; y < 2u; ++y)
                for (u16 x = 0u; x < 2u; ++x)
                    missing_face.SetPixel(static_cast<ECubemapFace>(face), x, y, {9.0f, 8.0f, 7.0f, 1.0f}, 0u);
        Require(!LT::BuildCpuEnvironmentSnapshot(missing_face, snapshot, error, 2u, 0.0f, 1.0f) && !error.empty(),
                "CubeMap extraction accepted a face without filled CPU backing");
        CheckColor(snapshot._faces[0]._texels[0], {1.0f, 0.0f, 0.0f, 1.0f},
                   "failed CubeMap extraction changed the previously committed environment snapshot");
    }

    class MockGeneratedCube final : public RenderTexture
    {
    public:
        explicit MockGeneratedCube(u16 width = 2u) : _face_size(width)
        {
            _width = width;
            _height = width;
            _dimension = ETextureDimension::kCube;
            _pixel_format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
            _mipmap_count = 1u;
            // Legacy cube RenderTexture descriptors store zero here; they still represent exactly one cube.
            _slice_num = 0u;
            _is_render_tex = true;
            for (u32 face = 0u; face < 6u; ++face)
                _colors[face] = Vector4f(float(face + 1u), float(face + 2u), float(face + 3u), 1.0f);
        }

        void *ReadBack(u16 mipmap, u16 array_slice, ECubemapFace face) override
        {
            _last_mipmap = mipmap;
            _last_array_slice = array_slice;
            const uint face_index = static_cast<uint>(face) - 1u;
            if (mipmap != 0u || array_slice != 0u || face_index >= 6u || face_index == _failed_face)
                return nullptr;
            const size_t texel_count = size_t(_face_size) * _face_size;
            auto *bytes = AL_ALLOC(u8, texel_count * sizeof(Vector4f));
            if (bytes == nullptr)
                return nullptr;
            for (size_t index = 0u; index < texel_count; ++index)
            {
                Vector4f color = _colors[face_index];
                if (index == 0u && face_index == 0u)
                    color.x = _nonfinite_first_face ? std::numeric_limits<float>::quiet_NaN() : color.x;
                std::memcpy(bytes + index * sizeof(Vector4f), &color, sizeof(color));
            }
            return bytes;
        }

        std::array<Vector4f, 6> _colors{};
        uint _failed_face = 0xffffffffu;
        bool _nonfinite_first_face = false;
        mutable u16 _last_mipmap = 0xffffu;
        mutable u16 _last_array_slice = 0xffffu;

    private:
        u16 _face_size = 0u;
    };

    void TestGeneratedEnvironmentSnapshot()
    {
        String error;
        auto generated = MakeRef<MockGeneratedCube>();
        LT::CpuEnvironmentSnapshot snapshot;
        Require(LT::BuildCpuEnvironmentSnapshot(*generated, snapshot, error, 4u, 0.5f * LT::kTransportPi, 2.0f), error.c_str());
        Require(generated->_last_mipmap == 0u && generated->_last_array_slice == 0u,
                "generated cube extraction must read mip zero and the only cube array");
        Require(snapshot._faces[0]._width == 2u && snapshot._faces[5]._texels.size() == 4u,
                "generated environment extraction must own all six decoded faces");
        for (uint face = 0u; face < 6u; ++face)
            CheckColor(snapshot._faces[face]._texels[0], generated->_colors[face], "generated cube face order/texel changed during snapshot");

        const std::array<float3, 6> face_directions{{
            float3(1.0f, 0.0f, 0.0f), float3(-1.0f, 0.0f, 0.0f), float3(0.0f, 1.0f, 0.0f),
            float3(0.0f, -1.0f, 0.0f), float3(0.0f, 0.0f, 1.0f), float3(0.0f, 0.0f, -1.0f)}};
        for (uint face = 0u; face < 6u; ++face)
        {
            const float3 world_direction = LT::InverseRotateEnvironmentDirection(face_directions[face], snapshot._rotation);
            const float3 radiance = EvaluateCpuEnvironment(snapshot, world_direction);
            Require(Near(radiance.x, generated->_colors[face].x * 2.0f) &&
                        Near(radiance.y, generated->_colors[face].y * 2.0f) &&
                        Near(radiance.z, generated->_colors[face].z * 2.0f),
                    "runtime rotation/intensity must be applied once to the generated cube face");
        }
        const float3 owned_before = EvaluateCpuEnvironment(snapshot, float3(1.0f, 0.0f, 0.0f));
        generated->_colors.fill(Vector4f(100.0f, 90.0f, 80.0f, 1.0f));
        Require(EvaluateCpuEnvironment(snapshot, float3(1.0f, 0.0f, 0.0f)) == owned_before,
                "generated environment snapshot must not retain the RenderTexture/readback source");
        for (uint face = 0u; face < 6u; ++face)
            generated->_colors[face] = Vector4f(float(face + 1u), float(face + 2u), float(face + 3u), 1.0f);

        EnvironmentRuntimeData runtime;
        runtime._sky_cubemap = generated;
        runtime._rotation = 0.5f * LT::kTransportPi;
        runtime._intensity = 2.0f;
        LT::CpuEnvironmentSnapshot runtime_snapshot;
        Require(LT::BuildCpuEnvironmentSnapshot(runtime, runtime_snapshot, error, 4u), error.c_str());
        const float3 runtime_radiance = EvaluateCpuEnvironment(runtime_snapshot, LT::InverseRotateEnvironmentDirection(float3(1.0f, 0.0f, 0.0f), runtime._rotation));
        Require(Near(runtime_radiance.x, 2.0f) && Near(runtime_radiance.y, 4.0f) && Near(runtime_radiance.z, 6.0f),
                "runtime extraction must route to the published sky cube and preserve its rotation/intensity");

        const auto preserved = runtime_snapshot._faces[0]._texels[0];
        generated->_failed_face = 3u;
        Require(!LT::BuildCpuEnvironmentSnapshot(*generated, runtime_snapshot, error, 4u, 0.0f, 1.0f) && !error.empty(),
                "failed generated face readback must fail the complete extraction");
        CheckColor(runtime_snapshot._faces[0]._texels[0], preserved,
                   "failed generated environment extraction must preserve the committed snapshot");

        generated->_failed_face = 0xffffffffu;
        generated->_nonfinite_first_face = true;
        Require(!LT::BuildCpuEnvironmentSnapshot(*generated, runtime_snapshot, error, 4u, 0.0f, 1.0f) && !error.empty(),
                "generated environment extraction must reject nonfinite decoded pixels");
        CheckColor(runtime_snapshot._faces[0]._texels[0], preserved,
                   "nonfinite generated environment must not replace a previously committed snapshot");

        generated->_nonfinite_first_face = false;
        Require(!LT::BuildCpuEnvironmentSnapshot(*generated, runtime_snapshot, error, 0u, 0.0f, 1.0f) && !error.empty(),
                "generated environment CDF resolution zero must be rejected");
        Require(!LT::BuildCpuEnvironmentSnapshot(*generated, runtime_snapshot, error, 4u,
                                                  std::numeric_limits<float>::quiet_NaN(), 1.0f) && !error.empty(),
                "generated environment nonfinite rotation must be rejected");
        Require(!LT::BuildCpuEnvironmentSnapshot(*generated, runtime_snapshot, error, 4u, 0.0f, -1.0f) && !error.empty(),
                "generated environment negative intensity must be rejected");
        MockGeneratedCube empty_cube(0u);
        Require(!LT::BuildCpuEnvironmentSnapshot(empty_cube, runtime_snapshot, error, 4u, 0.0f, 1.0f) && !error.empty(),
                "generated environment with an empty dimension must be rejected");
        CheckColor(runtime_snapshot._faces[0]._texels[0], preserved,
                   "invalid generated environment parameters must not replace a committed snapshot");
        EnvironmentRuntimeData missing_runtime;
        Require(!LT::BuildCpuEnvironmentSnapshot(missing_runtime, runtime_snapshot, error, 4u) && !error.empty(),
                "runtime environment extraction must reject a missing GPU source");
    }

    class FixtureStandardShader final : public Shader
    {
    public:
        FixtureStandardShader()
        {
            Name("defered_standard_lit");
            ShaderPass pass{};
            pass._index = 0u;
            pass._name = "M6 CPU Textured Fixture";
            pass._render_queue = Shader::kRenderQueueOpaque;
            pass._variants.emplace(0u, ShaderPass::PassVariant{});
            pass._shader_prop_infos.emplace_back(StandardMaterialProperty::kAlbedo._value_name, "Albedo", EShaderPropertyType::kColor,
                                                 Vector4f(0.8f, 0.4f, 0.2f, 1.0f));
            pass._shader_prop_infos.emplace_back(StandardMaterialProperty::kEmission._value_name, "Emission", EShaderPropertyType::kColor,
                                                 Vector4f(99.0f, 98.0f, 97.0f, 1.0f));
            for (const auto &info : {StandardMaterialProperty::kAlbedo, StandardMaterialProperty::kRoughness,
                                     StandardMaterialProperty::kMetallic, StandardMaterialProperty::kEmission})
                pass._shader_prop_infos.emplace_back(info._tex_name, info._tex_name, EShaderPropertyType::kTexture2D, Vector4f::kZero);
            AddScalar(pass, StandardMaterialProperty::kRoughness._value_name, 0.6f);
            AddScalar(pass, StandardMaterialProperty::kMetallic._value_name, 0.5f);
            AddScalar(pass, "_Anisotropy", 0.0f);
            AddScalar(pass, "_Transmission", 0.0f);
            _passes.push_back(std::move(pass));
        }

    private:
        static void AddScalar(ShaderPass &pass, const String &name, float value)
        {
            pass._shader_prop_infos.emplace_back(name, name, EShaderPropertyType::kRange, Vector4f(value, 0.0f, 0.0f, 0.0f));
        }
    };

    void UpdateTransforms(Scene &scene)
    {
        auto &registry = scene.GetRegister();
        Signature signature;
        signature.set(registry.GetComponentTypeID<TransformComponent>(), true);
        auto *system = registry.RegisterSystem<TransformSystem>(signature);
        for (Entity entity : registry.EntityView<TransformComponent>())
            registry.EntitySignatureChanged(entity);
        system->Update(registry, 0.0f);
    }

    void TestMaterialAndSceneExtraction()
    {
        AssetSystem resources;
        Scene scene("LightTransportM6TexturedScene", false);
        auto shader = MakeRef<FixtureStandardShader>();
        auto material = MakeRef<EngineMaterial>(shader.get(), "M6TexturedMaterial");
        auto color_owner = MakeRef<Texture2D>(MakeDesc(2u, 2u, EALGFormat::kALGFormatR8G8B8A8_UNORM));
        Texture2D &color = *color_owner;
        FillMip(color, 0u, {1.0f, 0.0f, 0.0f, 1.0f});
        color.SetPixel(1u, 0u, {0.0f, 1.0f, 0.0f, 1.0f}, 0u);
        const auto albedo_property = ShaderPropertyRegistry::Get().Intern(StandardMaterialProperty::kAlbedo._tex_name);
        material->SetTexture(ETextureUsage::kAlbedo, &color);
        material->SetTexture(ETextureUsage::kEmission, &color);
        SamplerDesc texture_sampler;
        texture_sampler._filter = EFilterMode::kPoint;
        texture_sampler._address_u = texture_sampler._address_v = EWrapMode::kClamp;
        color.SetSamplerDesc(texture_sampler);
        SamplerDesc override_sampler = texture_sampler;
        override_sampler._address_u = EWrapMode::kRepeat;
        material->SetSamplerOverride(albedo_property, override_sampler);
        LT::CpuTextureSampler sampled_sampler;
        String error;
        Require(LT::BuildCpuTextureSampler(material->GetTextureSamplerDesc(albedo_property), sampled_sampler, error), error.c_str());
        Require(sampled_sampler._filter == LT::CpuTextureFilter::kPoint && sampled_sampler._address_u == LT::CpuTextureAddress::kRepeat,
                "CPU sampler snapshot ignored material slot override");
        material->ClearSamplerOverride(albedo_property);
        Require(LT::BuildCpuTextureSampler(material->GetTextureSamplerDesc(albedo_property), sampled_sampler, error) &&
                    sampled_sampler._address_u == LT::CpuTextureAddress::kClamp, "CPU sampler snapshot did not restore inherited texture defaults");
        SamplerDesc anisotropic = texture_sampler;
        anisotropic._filter = EFilterMode::kAnisotropic;
        anisotropic._max_anisotropy = 8u;
        Require(!LT::BuildCpuTextureSampler(anisotropic, sampled_sampler, error) && !error.empty(),
                "native anisotropic CPU parity must fail explicitly until validated");
        anisotropic._max_anisotropy = 1u;
        Require(LT::BuildCpuTextureSampler(anisotropic, sampled_sampler, error) && sampled_sampler._filter == LT::CpuTextureFilter::kTrilinear,
                "anisotropy one must preserve the normalized trilinear sampler contract");

        auto black_emission = MakeRef<Texture2D>(MakeDesc(2u, 2u, EALGFormat::kALGFormatR8G8B8A8_UNORM));
        FillMip(*black_emission, 0u, Colors::kBlack);
        auto excluded_material = MakeRef<EngineMaterial>(shader.get(), "M6TexturedNonEmitter");
        excluded_material->SetTexture(ETextureUsage::kEmission, black_emission.get());

        auto mesh = MakeRef<Mesh>("M6TexturedTriangle");
        mesh->SetVertices(HeapVector<Vector3f, EMemoryTag::kResource>{{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f},
                                           {2.0f, 0.0f, 0.0f}, {3.0f, 0.0f, 0.0f}, {2.0f, 1.0f, 0.0f}});
        mesh->SetNormals(HeapVector<Vector3f, EMemoryTag::kResource>(6u, Vector3f(0.0f, 0.0f, 1.0f)));
        mesh->SetUVs(HeapVector<Vector2f, EMemoryTag::kResource>{{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f},
                                      {0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}});
        mesh->AddSubmesh(HeapVector<u32, EMemoryTag::kResource>{0u, 1u, 2u});
        mesh->AddSubmesh(HeapVector<u32, EMemoryTag::kResource>{3u, 4u, 5u});
        const Entity entity = scene.AddObject("TexturedTriangle", Guid("00000000-0000-0000-0000-000000000061"), true);
        auto &component = scene.GetRegister().AddComponent<StaticMeshComponent>(entity);
        component._p_mesh = mesh;
        component._p_mats.push_back(material);
        component._p_mats.push_back(excluded_material);
        component._material_guids.push_back(Guid("00000000-0000-0000-0000-000000000062"));
        component._material_guids.push_back(Guid("00000000-0000-0000-0000-000000000064"));
        scene.MarkStructureChanged();
        UpdateTransforms(scene);
        const auto strict = LT::BuildCpuTraceSceneSnapshot(scene);
        Require(!strict._success && !strict._error.empty(), "existing strict scene profile silently widened to textured/emissive inputs");
        const auto snapshot = LT::BuildCpuTraceSceneSnapshot(scene, 16u, LT::CpuTraceSceneProfile::kTexturedOpaque);
        Require(snapshot._success, snapshot._error.c_str());
        Require(snapshot._scene.Textures().size() == 2u, "scene extraction should share texture snapshots across slots and materials");
        const auto triangles = snapshot._scene.Triangles();
        Require(triangles.size() == 2u && triangles[0]._emitter_membership == LT::CpuTraceEmitterMembership::kIncluded &&
                    triangles[1]._emitter_membership == LT::CpuTraceEmitterMembership::kExcluded,
                "real ECS textured emission candidate filtering did not include the contributing UV triangle and exclude the black one");
        const auto evaluated = snapshot._scene.EvaluateMaterial(0u, {0.25f, 0.25f});
        Require(Near(evaluated._albedo.x, 0.8f) && evaluated._albedo.y == 0.0f && Near(evaluated._roughness, 0.6f) && Near(evaluated._metallic, 0.5f),
                "actual Standard Lit scene snapshot material evaluation differs");
        Require(Near(evaluated._emission.x, 1.0f) && evaluated._emission.y == 0.0f && evaluated._emission.z == 0.0f,
                "actual Standard Lit emission texture did not replace the color property");
        LT::CpuTransportSceneAccess access;
        LT::CpuTransportSceneOptions options;
        options._light_profile = LT::CpuTransportLightProfile::kGpuUniform;
        Require(LT::BuildCpuTransportSceneAccess(snapshot._scene, Vector3f::kZero, false, access, error, options), error.c_str());
        Require(access.Emitters().size() == 1u && access.Emitters()[0]._source_triangle_index == 0u,
                "only the texture-contributing ECS triangle should register as an emissive light");
        LT::CpuTraceRay emitter_ray;
        emitter_ray._origin = {0.25f, 0.25f, 1.0f};
        emitter_ray._direction = {0.0f, 0.0f, -1.0f};
        emitter_ray._t_min = 0.0f;
        emitter_ray._t_max = 2.0f;
        const auto registered_terminal = LT::TraceClosest(access, emitter_ray);
        Require(registered_terminal._type == LT::CpuTransportHitType::kEmitterSurface &&
                    Near(registered_terminal._radiance.x, 99.0f) && registered_terminal._radiance.y == 0.0f,
                "registered textured-emitter terminal radiance must multiply the emission constant by its texture");
        const Vector3f receiver(0.25f, 0.25f, 1.0f);
        const auto light_sample = LT::SampleLight(access, receiver, 0.37f, {0.36f, 0.64f});
        Require(light_sample._valid && light_sample._light_index == 0u && Near(light_sample._selection_pmf, 1.0f),
                "single registered emitter sampling should return a valid sample with unit selection PMF");
        const Vector2f sampled_uv(light_sample._position.x, light_sample._position.y);
        const auto sampled_surface_material = snapshot._scene.EvaluateMaterial(0u, sampled_uv);
        Require(Near(light_sample._radiance.x, 99.0f * sampled_surface_material._emission.x) &&
                    Near(light_sample._radiance.y, 99.0f * sampled_surface_material._emission.y),
                "emitter sample must evaluate constant-times-texture at its sampled UV while surface evaluation replaces the constant");
        LT::CpuTraceRay sampled_ray;
        sampled_ray._origin = receiver;
        sampled_ray._direction = light_sample._wi;
        sampled_ray._t_min = 0.0f;
        sampled_ray._t_max = light_sample._distance + 1e-3f;
        const auto sampled_hit = LT::TraceClosest(access, sampled_ray);
        Require(sampled_hit._type == LT::CpuTransportHitType::kEmitterSurface &&
                    Near(sampled_hit._surface._uv.x, sampled_uv.x) && Near(sampled_hit._surface._uv.y, sampled_uv.y),
                "sample-to-ray terminal hit did not restore the sampled emissive UV");
        Require(Near(sampled_hit._radiance.x, light_sample._radiance.x) &&
                    Near(LT::PdfLightForHit(access, receiver, sampled_hit), light_sample._pdf, 2e-4f),
                "emissive sample and terminal-hit radiance/PDF are incoherent");

        LT::CpuTransportSceneAccess power_access;
        options._light_profile = LT::CpuTransportLightProfile::kGpuPower;
        Require(LT::BuildCpuTransportSceneAccess(snapshot._scene, Vector3f::kZero, false, power_access, error, options), error.c_str());
        const auto power_sample = LT::SampleLight(power_access, receiver, 0.37f, {0.36f, 0.64f});
        Require(power_access.Emitters().size() == 1u && power_sample._valid && Near(power_sample._selection_pmf, 1.0f),
                "power profile changed textured-emitter candidate membership or single-emitter PMF");
        emitter_ray._origin = {2.25f, 0.25f, 1.0f};
        const auto excluded_terminal = LT::TraceClosest(access, emitter_ray);
        Require(excluded_terminal._type == LT::CpuTransportHitType::kSurface,
                "black-textured triangle must remain an ordinary terminal surface, not a registered emitter");
        const auto excluded_surface_material = snapshot._scene.EvaluateMaterial(1u, excluded_terminal._surface._uv);
        Require(excluded_surface_material._emission == Vector3f::kZero,
                "excluded terminal surface material should evaluate the black emission texture");
        color.SetPixel(0u, 0u, {0.0f, 0.0f, 1.0f, 1.0f}, 0u);
        const auto changed = LT::BuildCpuTraceSceneSnapshot(scene, 16u, LT::CpuTraceSceneProfile::kTexturedOpaque);
        Require(changed._success && changed._scene.SnapshotRevision() != snapshot._scene.SnapshotRevision(),
                "texture pixel edit did not change extraction revision");
        Require(Near(snapshot._scene.EvaluateMaterial(0u, {0.25f, 0.25f})._albedo.x, 0.8f) &&
                    Near(changed._scene.EvaluateMaterial(0u, {0.25f, 0.25f})._albedo.z, 0.2f), "texture edits leaked into prior immutable scene");
        material->SetTexture(ETextureUsage::kAlbedo, nullptr);
        material->SetTextureGuid(StandardMaterialProperty::kAlbedo._tex_name, Guid("00000000-0000-0000-0000-000000000063"));
        const auto missing = LT::BuildCpuTraceSceneSnapshot(scene, 16u, LT::CpuTraceSceneProfile::kTexturedOpaque);
        Require(!missing._success && !missing._error.empty(), "unresolved textured profile dependency silently sampled white");
    }
}

int main(int argc, char **argv)
{
    const std::filesystem::path root = argc > 1 ? argv[1] : "F:/AiluEngine/TestArtifacts/LightTransport_M6/texture-snapshot";
    std::filesystem::create_directories(root);
    std::filesystem::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int exit_code = 0;
    try
    {
        TestOwnedMipsAndFormats();
        TestImportedBacking();
        TestCubeMapSnapshot();
        TestGeneratedEnvironmentSnapshot();
        TestMaterialAndSceneExtraction();
        std::ofstream report(root / "texture-snapshot.json");
        report << "{\"passed\":true,\"checks\":" << s_checks
               << ",\"scope\":\"CPU-backed texture decode and actual Engine Standard Lit extraction; no GPU dispatch\"}\n";
        if (!report.good())
            throw std::runtime_error("could not write texture snapshot report");
        std::cout << "LightTransportTextureSnapshotSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportTextureSnapshotSmoke FAIL: " << error.what() << '\n';
        exit_code = 1;
    }
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return exit_code;
}
