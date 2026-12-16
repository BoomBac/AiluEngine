#include "Render/LightTransport/PathIntegrator.h"
#include "Render/ShaderInterop.h"

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render::LightTransport;

    uint s_checks = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    bool Near(float actual, float expected, float tolerance = 1e-5f)
    {
        return std::isfinite(actual) && std::abs(actual - expected) <= tolerance;
    }

    void CheckColor(CpuTextureTexel actual, CpuTextureTexel expected, const char *message)
    {
        Require(Near(actual.x, expected.x) && Near(actual.y, expected.y) && Near(actual.z, expected.z) && Near(actual.w, expected.w), message);
    }

    CpuTextureSnapshot MakeTexture()
    {
        CpuTextureSnapshot texture;
        texture._mips.push_back({2u, 2u, {{1.0f, 0.0f, 0.0f, 0.25f}, {0.0f, 1.0f, 0.0f, 0.5f},
                                          {0.0f, 0.0f, 1.0f, 0.75f}, {1.0f, 1.0f, 1.0f, 1.0f}}});
        texture._mips.push_back({1u, 1u, {{0.2f, 0.4f, 0.6f, 0.8f}}});
        return texture;
    }

    void TestSampling()
    {
        auto texture = MakeTexture();
        Require(ValidateCpuTexture(texture), "valid 2x2 mip chain was rejected");
        CpuTextureSampler sampler;
        sampler._filter = CpuTextureFilter::kPoint;
        const std::array<float2, 4> centers{{{0.25f, 0.25f}, {0.75f, 0.25f}, {0.25f, 0.75f}, {0.75f, 0.75f}}};
        for (size_t index = 0u; index < centers.size(); ++index)
        {
            CheckColor(SampleCpuTexture(texture, sampler, centers[index]), texture._mips[0]._texels[index], "point texel center differs");
            CheckColor(SampleCpuTexture(texture, sampler, centers[index] + float2(-2.0f, 3.0f)), texture._mips[0]._texels[index],
                       "repeat address differs after signed UV shifts");
        }
        sampler._address_u = sampler._address_v = CpuTextureAddress::kMirror;
        CheckColor(SampleCpuTexture(texture, sampler, {-0.25f, 0.25f}), {1.0f, 0.0f, 0.0f, 0.25f}, "negative mirror address differs");
        CheckColor(SampleCpuTexture(texture, sampler, {1.25f, 0.25f}), {0.0f, 1.0f, 0.0f, 0.5f}, "positive mirror address differs");
        sampler._address_u = sampler._address_v = CpuTextureAddress::kClamp;
        CheckColor(SampleCpuTexture(texture, sampler, {-4.0f, 8.0f}), {0.0f, 0.0f, 1.0f, 0.75f}, "point clamp address differs");
        sampler._address_u = sampler._address_v = CpuTextureAddress::kBorder;
        sampler._border_color = {0.3f, 0.2f, 0.1f, 0.4f};
        CheckColor(SampleCpuTexture(texture, sampler, {-0.25f, 0.25f}), sampler._border_color, "point border color differs");
        sampler._filter = CpuTextureFilter::kBilinear;
        sampler._border_color = CpuTextureTexel::kZero;
        CheckColor(SampleCpuTexture(texture, sampler, {0.0f, 0.0f}), {0.25f, 0.0f, 0.0f, 0.0625f}, "bilinear border footprint differs");
        sampler._address_u = sampler._address_v = CpuTextureAddress::kClamp;
        CheckColor(SampleCpuTexture(texture, sampler, {0.0f, 0.0f}), {1.0f, 0.0f, 0.0f, 0.25f}, "bilinear clamp footprint differs");
        CheckColor(SampleCpuTexture(texture, sampler, {0.5f, 0.5f}), {0.5f, 0.5f, 0.5f, 0.625f}, "bilinear four-texel mean differs");
        sampler._address_u = sampler._address_v = CpuTextureAddress::kRepeat;
        CheckColor(SampleCpuTexture(texture, sampler, {0.0f, 0.0f}), {0.5f, 0.5f, 0.5f, 0.625f}, "bilinear seam footprint differs");
        sampler._filter = CpuTextureFilter::kTrilinear;
        CheckColor(SampleCpuTexture(texture, sampler, {0.5f, 0.5f}, 0.5f), {0.35f, 0.45f, 0.55f, 0.7125f}, "trilinear half-LOD mean differs");
        sampler._min_lod = 1.0f;
        CheckColor(SampleCpuTexture(texture, sampler, {0.25f, 0.25f}, -5.0f), {0.2f, 0.4f, 0.6f, 0.8f}, "sampler min LOD clamp differs");
        sampler._min_lod = 0.0f;
        sampler._max_lod = 0.0f;
        CheckColor(SampleCpuTexture(texture, sampler, {0.25f, 0.25f}, 5.0f), {1.0f, 0.0f, 0.0f, 0.25f}, "sampler max LOD clamp differs");

        CpuTextureSnapshot grid;
        CpuTextureMip mip;
        mip._width = mip._height = 4u;
        for (uint index = 0u; index < 16u; ++index)
            mip._texels.push_back({float(index) / 16.0f, float(index % 4u), float(index / 4u), 1.0f});
        grid._mips.push_back(mip);
        sampler = {};
        sampler._filter = CpuTextureFilter::kPoint;
        for (uint y = 0u; y < 4u; ++y)
            for (uint x = 0u; x < 4u; ++x)
                CheckColor(SampleCpuTexture(grid, sampler, {(float(x) + 0.5f) / 4.0f, (float(y) + 0.5f) / 4.0f}), mip._texels[y * 4u + x],
                           "4x4 point sample differs from independent texel index");
        sampler._filter = CpuTextureFilter::kBilinear;
        CheckColor(SampleCpuTexture(grid, sampler, {0.5f, 0.5f}), {7.5f / 16.0f, 1.5f, 1.5f, 1.0f}, "4x4 bilinear interior mean differs");

        texture._mips[1]._width = 2u;
        Require(!ValidateCpuTexture(texture), "mismatched mip dimensions were accepted");
        texture = MakeTexture();
        texture._mips[0]._texels[0].z = std::numeric_limits<float>::quiet_NaN();
        Require(!ValidateCpuTexture(texture), "non-finite texture sample was accepted");
        sampler._max_lod = -1.0f;
        Require(!ValidateCpuTextureSampler(sampler), "reversed sampler LOD interval was accepted");
        sampler = {};
        sampler._filter = CpuTextureFilter::kAnisotropic;
        Require(!ValidateCpuTextureSampler(sampler), "unsupported native anisotropic parity silently became trilinear");
        sampler._filter = CpuTextureFilter::kPoint;
        sampler._address_u = sampler._address_v = CpuTextureAddress::kBorder;
        sampler._border_color = {0.3f, 0.4f, 0.5f, 0.6f};
        CpuTextureSnapshot red;
        red._sampled_channels = 1u;
        red._mips.push_back({1u, 1u, {{0.25f, 0.0f, 0.0f, 1.0f}}});
        CheckColor(SampleCpuTexture(red, sampler, {-1.0f, 0.5f}), {0.3f, 0.0f, 0.0f, 1.0f},
                   "R-only border must preserve shader missing-channel defaults");
        red._alpha_only = true;
        red._mips[0]._texels[0] = {0.0f, 0.0f, 0.0f, 0.25f};
        CheckColor(SampleCpuTexture(red, sampler, {-1.0f, 0.5f}), {0.0f, 0.0f, 0.0f, 0.6f},
                   "alpha-only border must zero RGB and retain border alpha");
    }

    void TestSharedMaterial()
    {
        PathMaterialParameters parameters{};
        parameters._base_color = {0.8f, 0.4f, 0.2f};
        parameters._opacity = 0.8f;
        parameters._roughness = 0.6f;
        parameters._metallic = 0.5f;
        parameters._ior = 1.5f;
        parameters._emission = {3.0f, 2.0f, 1.0f};
        parameters._emission_strength = 2.0f;
        auto material = EvaluatePathMaterialSamples(parameters, {0.5f, 0.25f, 2.0f}, 0.25f, 0.5f, 0.2f, {0.2f, 0.4f, 0.6f}, false);
        Require(Near(material._albedo.x, 0.4f) && Near(material._albedo.y, 0.1f) && Near(material._albedo.z, 0.4f),
                "shared material albedo multiplication differs");
        Require(Near(material._roughness, 0.3f) && Near(material._metallic, 0.1f), "shared material scalar texture multiplication differs");
        Require(Near(material._emission.x, 6.0f) && Near(material._emission.y, 4.0f) && Near(material._emission.z, 2.0f),
                "untextured emission lost its constant or strength");
        Require(material._opacity == 1.0f && !material._is_glass, "opaque material must ignore alpha coverage");
        parameters._alpha_blend = true;
        material = EvaluatePathMaterialSamples(parameters, {1.0f, 1.0f, 1.0f}, 0.25f, 8.0f, -1.0f, {0.2f, 0.4f, 0.6f}, true);
        Require(Near(material._opacity, 0.2f) && material._roughness == 1.0f && material._metallic == 0.0f,
                "material alpha and scalar clamps differ");
        Require(Near(material._emission.x, 0.4f) && Near(material._emission.y, 0.8f) && Near(material._emission.z, 1.2f),
                "emission texture must replace the emission color before strength");
    }

    void TestUVTransforms()
    {
        using Ailu::Render::ApplyMaterialUV;
        using Ailu::Render::ResolveMaterialUV;
        using Ailu::Render::float4;
        const float2 uv(0.25f, 0.25f);
        const Ailu::Render::MaterialData legacy{};
        Require(sizeof(legacy) == 240u && ResolveMaterialUV(uv, legacy._base_color_uv, legacy._uv_transform_mask, 0u) == uv,
                "legacy zero GPU material must retain identity UVs with the new stride");
        const float4 transform(-2.0f, 0.0f, 0.75f, 0.5f);
        for (uint slot = 0u; slot < 6u; ++slot)
        {
            Require(ResolveMaterialUV(uv, transform, 1u << slot, slot) == float2(0.25f, 0.5f),
                    "all six enabled slots preserve negative/zero scales and offsets");
            Require(ResolveMaterialUV(uv, transform, 0x3fu ^ (1u << slot), slot) == uv,
                    "UV slot mask does not leak a transform from a different slot");
        }
        const auto tiny = ApplyMaterialUV(uv, float4(1e-9f, 1e-12f, 0.0f, 0.0f));
        Require(tiny.x == 0.25f * 1e-9f && tiny.y == 0.25f * 1e-12f && tiny.x > 0.0f && tiny.y > 0.0f,
                "small finite scales must not collapse through scale-minus-one quantization");
        std::array<CpuTextureSnapshot, 1u> textures{MakeTexture()};
        std::array<CpuTraceMaterial, 1u> materials{};
        auto &material = materials[0];
        material._albedo = {0.8f, 0.4f, 0.2f};
        material._roughness = 0.6f;
        material._metallic = 0.8f;
        material._has_textures = true;
        material._alpha_blend = true;
        material._is_opaque = false;
        for (auto *binding : {&material._albedo_texture, &material._roughness_texture, &material._metallic_texture, &material._emission_texture})
        {
            Require(binding->_uv_transform == float4(1.0f, 1.0f, 0.0f, 0.0f), "old CPU bindings default to full identity");
            binding->_texture_index = 0u;
            binding->_sampler._filter = CpuTextureFilter::kPoint;
        }
        material._albedo_texture._uv_transform = {1.0f, 1.0f, 0.5f, 0.0f};
        material._roughness_texture._uv_transform = {1.0f, 1.0f, 0.0f, 0.5f};
        material._metallic_texture._uv_transform = {0.0f, 0.0f, 0.25f, 0.25f};
        material._emission_texture._uv_transform = {1.0f, 1.0f, 0.5f, 0.5f};
        CpuTraceTriangle triangle;
        triangle._positions[0] = {0.0f, 0.0f, 0.0f};
        triangle._positions[1] = {1.0f, 0.0f, 0.0f};
        triangle._positions[2] = {0.0f, 1.0f, 0.0f};
        triangle._material_index = 0u;
        for (auto &normal : triangle._normals)
            normal = {0.0f, 0.0f, 1.0f};
        const std::array<CpuTraceTriangle, 1u> triangles{triangle};
        CpuTraceScene scene;
        String error;
        CpuTraceSceneInput input{triangles, materials, {}, 801u, textures, CpuTraceSceneProfile::kStandardSurface};
        Require(scene.Build(input, error), error.c_str());
        const auto sampled = scene.EvaluateMaterial(0u, uv);
        Require(sampled._albedo.x == 0.0f && Near(sampled._albedo.y, 0.4f) && sampled._albedo.z == 0.0f && Near(sampled._opacity, 0.5f),
                "base color and alpha must sample the same independently transformed coordinates");
        Require(sampled._roughness == 0.0f && Near(sampled._metallic, 0.8f), "roughness and metallic must use their own transforms");
        Require(sampled._emission == float3(1.0f, 1.0f, 1.0f), "emission must sample its own transformed coordinates");
        material._roughness_texture._uv_transform.x = std::numeric_limits<float>::infinity();
        Require(!scene.Build(input, error) && scene.SnapshotRevision() == 801u, "invalid CPU UV transforms must fail transactionally");
    }

    void TestSceneMaterialAndPath()
    {
        Vector<CpuTextureSnapshot> textures{MakeTexture()};
        Vector<CpuTraceMaterial> materials(1u);
        auto &material = materials[0];
        material._albedo = {0.8f, 0.4f, 0.2f};
        material._emission = {99.0f, 98.0f, 97.0f};
        material._roughness = 0.6f;
        material._metallic = 0.8f;
        material._has_textures = true;
        for (auto *binding : {&material._albedo_texture, &material._roughness_texture, &material._metallic_texture, &material._emission_texture})
        {
            binding->_texture_index = 0u;
            binding->_sampler._filter = CpuTextureFilter::kPoint;
        }
        CpuTraceTriangle triangle;
        triangle._positions[0] = {0.0f, 0.0f, 0.0f};
        triangle._positions[1] = {1.0f, 0.0f, 0.0f};
        triangle._positions[2] = {0.0f, 1.0f, 0.0f};
        triangle._uvs[0] = {0.0f, 0.0f};
        triangle._uvs[1] = {1.0f, 0.0f};
        triangle._uvs[2] = {0.0f, 1.0f};
        triangle._material_index = 0u;
        for (auto &normal : triangle._normals)
            normal = {0.0f, 0.0f, 1.0f};
        const std::array<CpuTraceTriangle, 1> triangles{triangle};
        CpuTraceScene scene;
        CpuTraceSceneInput input{triangles, materials, {}, 123u, textures, CpuTraceSceneProfile::kTexturedOpaque};
        String error;
        Require(scene.Build(input, error), error.c_str());
        Require(scene.Textures().size() == 1u && scene.Profile() == CpuTraceSceneProfile::kTexturedOpaque, "scene lost texture snapshot or profile");
        auto evaluated = scene.EvaluateMaterial(0u, {0.25f, 0.25f});
        Require(Near(evaluated._albedo.x, 0.8f) && evaluated._albedo.y == 0.0f && Near(evaluated._roughness, 0.6f) && Near(evaluated._metallic, 0.8f),
                "scene material did not sample matching UV and scalar channels");
        Require(Near(evaluated._emission.x, 1.0f) && evaluated._emission.y == 0.0f && evaluated._emission.z == 0.0f,
                "scene textured emission did not replace constant emission");
        evaluated = scene.EvaluateMaterial(0u, {0.75f, 0.25f});
        Require(evaluated._albedo.x == 0.0f && Near(evaluated._albedo.y, 0.4f) && evaluated._roughness == 0.0f && evaluated._metallic == 0.0f,
                "scene material ignored a second UV position");
        textures[0]._mips[0]._texels[0] = CpuTextureTexel::kZero;
        materials[0]._albedo = float3::kZero;
        evaluated = scene.EvaluateMaterial(0u, {0.25f, 0.25f});
        Require(Near(evaluated._albedo.x, 0.8f) && Near(evaluated._emission.x, 1.0f), "scene snapshot retained mutable texture or material storage");

        CpuTraceScene invalid;
        input._profile = CpuTraceSceneProfile::kUntexturedOpaque;
        Require(!invalid.Build(input, error), "default strict profile accepted textured material");
        input._profile = CpuTraceSceneProfile::kTexturedOpaque;
        materials[0]._albedo_texture._texture_index = 9u;
        Require(!scene.Build(input, error) && scene.SnapshotRevision() == 123u && Near(scene.EvaluateMaterial(0u, {0.25f, 0.25f})._albedo.x, 0.8f),
                "missing texture binding must fail transactionally");
        materials[0]._albedo_texture._texture_index = 0u;
        materials[0]._roughness_texture._sampler._min_lod = std::numeric_limits<float>::infinity();
        Require(!invalid.Build(input, error), "invalid material sampler was accepted");
        materials[0] = scene.Materials()[0];
        textures[0] = MakeTexture();
        textures[0]._is_srgb = true;
        materials[0]._albedo_texture._sampler._address_u = CpuTextureAddress::kBorder;
        materials[0]._albedo_texture._sampler._border_color = {0.3f, 0.0f, 1.0f, 1.0f};
        Require(!scene.Build(input, error) && !error.empty() && scene.SnapshotRevision() == 123u &&
                    Near(scene.EvaluateMaterial(0u, {0.25f, 0.25f})._albedo.x, 0.8f),
                "unverified arbitrary sRGB border must be rejected transactionally");
        materials[0]._albedo_texture._sampler._border_color = {0.0f, 1.0f, 0.0f, 1.0f};
        Require(invalid.Build(input, error), "exact 0/1 sRGB border components must remain supported");

        CpuTransportSceneAccess access;
        Require(!BuildCpuTransportSceneAccess(scene, float3::kZero, false, access, error) && !error.empty(),
                "textured emissive-light registration must be explicitly rejected until Gate B");
        materials[0] = scene.Materials()[0];
        materials[0]._emission = float3::kZero;
        textures[0] = MakeTexture();
        CpuTraceScene terminal_scene;
        Require(terminal_scene.Build(input, error), error.c_str());
        Require(BuildCpuTransportSceneAccess(terminal_scene, float3::kZero, false, access, error), error.c_str());
        Require(access.Emitters().empty(), "zero constant emission must not register a textured triangle as a light");
        CpuTraceRay ray;
        ray._origin = {0.25f, 0.25f, 1.0f};
        ray._direction = {0.0f, 0.0f, -1.0f};
        ray._t_max = 2.0f;
        CpuPathIntegratorSettings settings;
        settings._max_scatter_depth = 0u;
        const auto result = IntegratePathRadiance(access, ray, 17u, settings);
        Require(result._success, result._error.c_str());
        Require(Near(result._radiance.x, 1.0f) && Near(result._radiance.y, 0.0f) && Near(result._radiance.z, 0.0f),
                "terminal path emission did not evaluate texture at restored hit UV");
        Require(BuildCpuTransportSceneAccess(terminal_scene, float3::kZero, false, access, error, 1.0f), error.c_str());
        const auto biased_result = IntegratePathRadiance(access, ray, 17u, settings);
        Require(biased_result._success && Near(biased_result._radiance.x, 0.2f) && Near(biased_result._radiance.y, 0.4f) &&
                    Near(biased_result._radiance.z, 0.6f), "terminal path emission ignored nonzero manual material mip bias");
    }

    void TestTexturedScattering()
    {
        CpuTextureSnapshot texture;
        texture._mips.push_back({2u, 2u, Vector<CpuTextureTexel>(4u, CpuTextureTexel(0.25f, 0.5f, 0.75f, 1.0f))});
        texture._mips.push_back({1u, 1u, {{0.75f, 0.25f, 0.5f, 1.0f}}});
        const std::array<CpuTextureSnapshot, 1> textures{texture};
        CpuTraceMaterial textured_material;
        textured_material._albedo = {0.8f, 0.6f, 0.4f};
        textured_material._roughness = 0.8f;
        textured_material._metallic = 0.8f;
        textured_material._has_textures = true;
        for (auto *binding : {&textured_material._albedo_texture, &textured_material._roughness_texture, &textured_material._metallic_texture})
        {
            binding->_texture_index = 0u;
            binding->_sampler._filter = CpuTextureFilter::kPoint;
        }
        CpuTraceTriangle triangle;
        triangle._positions[0] = {-10.0f, -10.0f, 1.0f};
        triangle._positions[1] = {10.0f, -10.0f, 1.0f};
        triangle._positions[2] = {0.0f, 10.0f, 1.0f};
        triangle._material_index = 0u;
        for (uint corner = 0u; corner < 3u; ++corner)
        {
            triangle._normals[corner] = {0.0f, 0.0f, 1.0f};
            triangle._uvs[corner] = {0.25f, 0.25f};
        }
        const std::array<CpuTraceTriangle, 1> triangles{triangle};
        const std::array<CpuTraceMaterial, 1> textured_materials{textured_material};
        CpuTraceScene textured_scene;
        String error;
        Require(textured_scene.Build({triangles, textured_materials, {}, 410u, textures, CpuTraceSceneProfile::kTexturedOpaque}, error), error.c_str());
        const float3 environment(0.7f, 0.5f, 0.3f);
        CpuTraceRay ray;
        ray._origin = {0.0f, 0.0f, 0.0f};
        ray._direction = {0.0f, 0.0f, 1.0f};
        ray._t_max = 100.0f;
        CpuPathIntegratorSettings path_settings;
        path_settings._seed = 0x56a1u;
        path_settings._sample_count = 128u;
        path_settings._max_scatter_depth = 1u;
        CpuIrradianceSettings irradiance_settings;
        irradiance_settings._seed = path_settings._seed;
        irradiance_settings._sample_count = path_settings._sample_count;
        CpuIrradianceReceiver receiver;

        for (uint mip = 0u; mip < 2u; ++mip)
        {
            // These constants are the independently calculated products of each texture mip and the source material.
            CpuTraceMaterial reference_material;
            reference_material._albedo = mip == 0u ? float3(0.2f, 0.3f, 0.3f) : float3(0.6f, 0.15f, 0.2f);
            reference_material._roughness = reference_material._metallic = mip == 0u ? 0.2f : 0.6f;
            const std::array<CpuTraceMaterial, 1> reference_materials{reference_material};
            CpuTraceScene reference_scene;
            Require(reference_scene.Build({triangles, reference_materials, {}, 420u + mip}, error), error.c_str());
            CpuTransportSceneAccess textured_access;
            CpuTransportSceneAccess reference_access;
            Require(BuildCpuTransportSceneAccess(textured_scene, environment, true, textured_access, error, float(mip)), error.c_str());
            Require(BuildCpuTransportSceneAccess(reference_scene, environment, true, reference_access, error), error.c_str());
            const auto textured_path = IntegratePathRadiance(textured_access, ray, 29u, path_settings);
            const auto reference_path = IntegratePathRadiance(reference_access, ray, 29u, path_settings);
            Require(textured_path._success && reference_path._success && reference_path._radiance.x > 0.0f, "scattering path fixture failed or stayed black");
            Require(Near(textured_path._radiance.x, reference_path._radiance.x) && Near(textured_path._radiance.y, reference_path._radiance.y) &&
                        Near(textured_path._radiance.z, reference_path._radiance.z), "textured path BSDF/NEE differs from equivalent raw material");
            const auto textured_irradiance = IntegrateSingleBounceIndirect(textured_access, receiver, 29u, irradiance_settings);
            const auto reference_irradiance = IntegrateSingleBounceIndirect(reference_access, receiver, 29u, irradiance_settings);
            Require(textured_irradiance._success && reference_irradiance._success && reference_irradiance._irradiance.x > 0.0f,
                    "single-bounce scattering fixture failed or stayed black");
            Require(Near(textured_irradiance._irradiance.x, reference_irradiance._irradiance.x) &&
                        Near(textured_irradiance._irradiance.y, reference_irradiance._irradiance.y) &&
                        Near(textured_irradiance._irradiance.z, reference_irradiance._irradiance.z),
                    "textured M3 BSDF/NEE differs from equivalent raw material or ignored manual bias");
        }
    }
}

int main(int argc, char **argv)
{
    const std::filesystem::path root = argc > 1 ? argv[1] : "F:/AiluEngine/TestArtifacts/LightTransport_M6/material-cpu";
    try
    {
        std::filesystem::create_directories(root);
        TestSampling();
        TestSharedMaterial();
        TestUVTransforms();
        TestSceneMaterialAndPath();
        TestTexturedScattering();
        std::ofstream report(root / "material-cpu.json");
        report << "{\"passed\":true,\"checks\":" << s_checks
               << ",\"scope\":\"CPU independent texture expectations, shared material, textured terminal/scattering path and M3 manual bias\"}\n";
        if (!report.good())
            throw std::runtime_error("could not write material CPU report");
        std::cout << "LightTransportMaterialSmoke PASS checks=" << s_checks << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportMaterialSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
