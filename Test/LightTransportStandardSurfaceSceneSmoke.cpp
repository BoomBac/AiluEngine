#include "Render/Shader.h"
#include "Render/ShaderBindingLayout.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/LightTransport/CpuTraceSceneAdapter.h"
#include "Render/LightTransport/CpuTransportSceneAccess.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/TransformSystem.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    using namespace Ailu::ECS;
    using namespace Ailu::SceneManagement;
    namespace LT = Ailu::Render::LightTransport;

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

    TextureDesc MakeTextureDesc()
    {
        TextureDesc desc;
        desc._width = 1u;
        desc._height = 1u;
        desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        desc._mip_num = 1u;
        desc._is_linear = true;
        return desc;
    }

    class FixtureStandardShader final : public Shader
    {
    public:
        FixtureStandardShader()
        {
            Name("defered_standard_lit");
            ShaderPass pass{};
            pass._index = 0u;
            pass._name = "M6 Standard Surface Fixture";
            pass._render_queue = Shader::kRenderQueueOpaque;
            pass._variants.emplace(0u, ShaderPass::PassVariant{});
            pass._shader_prop_infos.emplace_back(StandardMaterialProperty::kAlbedo._value_name, "Albedo", EShaderPropertyType::kColor,
                                                 Vector4f(0.8f, 0.7f, 0.6f, 0.35f));
            pass._shader_prop_infos.emplace_back(StandardMaterialProperty::kEmission._value_name, "Emission", EShaderPropertyType::kColor,
                                                 Vector4f::kZero);
            for (const auto &info : {StandardMaterialProperty::kAlbedo, StandardMaterialProperty::kRoughness,
                                     StandardMaterialProperty::kMetallic, StandardMaterialProperty::kEmission})
                pass._shader_prop_infos.emplace_back(info._tex_name, info._tex_name, EShaderPropertyType::kTexture2D, Vector4f::kZero);
            AddScalar(pass, StandardMaterialProperty::kRoughness._value_name, 0.4f);
            AddScalar(pass, StandardMaterialProperty::kMetallic._value_name, 0.1f);
            AddScalar(pass, StandardMaterialProperty::kAnisotropy._value_name, 0.0f);
            AddScalar(pass, "_IOR", 1.33f);
            AddScalar(pass, "_Transmission", 0.65f);
            AddScalar(pass, "_AttenuationDistance", 2.0f);
            pass._shader_prop_infos.emplace_back("_AttenuationColor", "Attenuation Color", EShaderPropertyType::kColor,
                                                 Vector4f(0.25f, 0.5f, 1.0f, 1.0f));
            AddFloatBinding(pass, StandardMaterialProperty::kRoughness._value_name, 32u);
            AddFloatBinding(pass, StandardMaterialProperty::kMetallic._value_name, 36u);
            AddFloatBinding(pass, StandardMaterialProperty::kAnisotropy._value_name, 40u);
            AddFloatBinding(pass, "_IOR", 44u);
            AddFloatBinding(pass, "_Transmission", 48u);
            AddFloatBinding(pass, "_AttenuationDistance", 52u);
            AddVectorBinding(pass, StandardMaterialProperty::kAlbedo._value_name, 64u);
            AddVectorBinding(pass, StandardMaterialProperty::kEmission._value_name, 80u);
            AddVectorBinding(pass, "_AttenuationColor", 96u);
            auto &variant = pass._variants.at(0u);
            variant._binding_layout = BuildShaderBindingLayout(variant._bind_res_infos);
            _passes.push_back(std::move(pass));
        }

    private:
        static void AddScalar(ShaderPass &pass, const String &name, float value)
        {
            pass._shader_prop_infos.emplace_back(name, name, EShaderPropertyType::kRange, Vector4f(value, 0.0f, 0.0f, 0.0f));
        }

        static void AddFloatBinding(ShaderPass &pass, const String &name, u32 offset)
        {
            ShaderBindResourceInfo binding(EBindResDescType(EBindResDescType::kCBufferAttribute | EBindResDescType::kCBufferFloat),
                                           (offset << 16u) | static_cast<u32>(sizeof(float)), 0u, name);
            binding._bind_flag = ShaderBindResourceInfo::kBindFlagPerMaterial;
            binding._cbuf_size = 256u;
            pass._variants.at(0u)._bind_res_infos.emplace(name, std::move(binding));
        }

        static void AddVectorBinding(ShaderPass &pass, const String &name, u32 offset)
        {
            ShaderBindResourceInfo binding(EBindResDescType(EBindResDescType::kCBufferAttribute | EBindResDescType::kCBufferFloats),
                                           (offset << 16u) | static_cast<u32>(sizeof(Vector4f)), 0u, name);
            binding._bind_flag = ShaderBindResourceInfo::kBindFlagPerMaterial;
            binding._cbuf_size = 256u;
            pass._variants.at(0u)._bind_res_infos.emplace(name, std::move(binding));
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

    void TestStandardSurfaceSnapshot()
    {
        AssetSystem resources;
        Scene scene("LightTransportStandardSurfaceScene", false);
        auto shader = MakeRef<FixtureStandardShader>();
        auto material = MakeRef<Material>(shader.get(), "AlphaTestGlass");
        material->SurfaceType(ESurfaceType::kAlphaTest);
        auto albedo = MakeRef<Texture2D>(MakeTextureDesc());
        albedo->SetPixel(0u, 0u, {0.5f, 0.75f, 1.0f, 0.4f}, 0u);
        material->SetTexture(ETextureUsage::kAlbedo, albedo.get());

        auto mesh = MakeRef<Mesh>("StandardSurfaceTriangle");
        mesh->SetVertices(HeapVector<Vector3f, EMemoryTag::kResource>{{-1.0f, -1.0f, 0.0f}, {1.0f, -1.0f, 0.0f}, {0.0f, 1.0f, 0.0f}});
        mesh->SetNormals(HeapVector<Vector3f, EMemoryTag::kResource>(3u, Vector3f(0.0f, 0.0f, 1.0f)));
        mesh->SetUVs(HeapVector<Vector2f, EMemoryTag::kResource>{{0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 1.0f}});
        mesh->AddSubmesh(HeapVector<u32, EMemoryTag::kResource>{0u, 1u, 2u});
        const Entity entity = scene.AddObject("StandardSurface", Guid("00000000-0000-0000-0000-000000000071"), true);
        auto &component = scene.GetRegister().AddComponent<StaticMeshComponent>(entity);
        component._p_mesh = mesh;
        component._p_mats.push_back(material);
        component._material_guids.push_back(Guid("00000000-0000-0000-0000-000000000072"));
        scene.MarkStructureChanged();
        UpdateTransforms(scene);

        const auto strict = LT::BuildCpuTraceSceneSnapshot(scene);
        Require(!strict._success && !strict._error.empty(), "legacy opaque profile unexpectedly accepted alpha-test material");
        const auto snapshot = LT::BuildCpuTraceSceneSnapshot(scene, 4u, LT::CpuTraceSceneProfile::kStandardSurface);
        Require(snapshot._success, snapshot._error.c_str());
        const auto materials = snapshot._scene.Materials();
        Require(materials.size() == 1u && materials[0]._is_opaque && !materials[0]._alpha_blend,
                "alpha-test queue must remain opaque to the path material coverage contract");
        Require(Near(materials[0]._opacity, 0.35f) && Near(materials[0]._ior, 1.33f) && Near(materials[0]._transmission, 0.65f),
                "CPU scene extraction lost Standard Lit opacity, IOR or transmission parameters");
        Require(Near(materials[0]._sigma_a.x, -std::log(0.25f) / 2.0f) &&
                    Near(materials[0]._sigma_a.y, -std::log(0.5f) / 2.0f) && Near(materials[0]._sigma_a.z, 0.0f),
                "CPU scene extraction lost Beer-Lambert absorption coefficients");
        Require(materials[0]._albedo_texture._texture_index != LT::kNoCpuTraceTexture &&
                    snapshot._scene.Textures().size() == 1u,
                "Standard Surface profile did not own a CPU snapshot of the base-color texture");
        const auto evaluated = snapshot._scene.EvaluateMaterial(0u, {0.5f, 0.5f});
        Require(Near(evaluated._albedo.x, 0.4f) && Near(evaluated._albedo.y, 0.525f) && Near(evaluated._albedo.z, 0.6f),
                "Standard Surface base-color texture evaluation differs");
        Require(evaluated._opacity == 1.0f && evaluated._is_glass && !evaluated._is_smooth_dielectric,
                "alpha-test queue must remain opaque while preserving its Standard Lit glass parameters");

        LT::CpuTransportSceneAccess access;
        LT::CpuTransportSceneOptions options;
        options._light_profile = LT::CpuTransportLightProfile::kGpuUniform;
        String error;
        Require(LT::BuildCpuTransportSceneAccess(snapshot._scene, Vector3f::kZero, false, access, error, options), error.c_str());
        LT::CpuTraceRay ray;
        ray._origin = {0.0f, 0.0f, 1.0f};
        ray._direction = {0.0f, 0.0f, -1.0f};
        ray._t_min = 0.001f;
        ray._t_max = 4.0f;
        const auto hit = LT::TraceClosest(access, ray);
        Require(hit._type == LT::CpuTransportHitType::kSurface && Near(hit._material._opacity, 1.0f) &&
                    Near(hit._material._ior, 1.33f) && Near(hit._material._transmission, 0.65f),
                "transport surface hit did not carry its evaluated material without a second trace");
        const u64 revision = snapshot._scene.SnapshotRevision();
        material->SetFloat("_Transmission", 0.5f);
        const auto changed = LT::BuildCpuTraceSceneSnapshot(scene, 4u, LT::CpuTraceSceneProfile::kStandardSurface);
        Require(changed._success && changed._scene.SnapshotRevision() != revision &&
                    Near(changed._scene.Materials()[0]._transmission, 0.5f),
                "Standard Surface property edits did not update the owned snapshot revision");
        Require(Near(snapshot._scene.Materials()[0]._transmission, 0.65f),
                "Standard Surface property edits changed an already committed immutable snapshot");
        auto *transform = scene.GetRegister().GetComponent<TransformComponent>(entity);
        transform->SetLocalScale({-1.0f, 1.0f, 1.0f});
        UpdateTransforms(scene);
        const auto mirrored = LT::BuildCpuTraceSceneSnapshot(scene, 4u, LT::CpuTraceSceneProfile::kStandardSurface);
        Require(!mirrored._success && mirrored._error.find("negative-determinant") != String::npos,
                "StandardSurface must explicitly reject the unvalidated mirrored GPU path-normal convention");
    }
}

int main(int argc, char **argv)
{
    const std::filesystem::path root = argc > 1 ? argv[1] :
        "F:/AiluEngine/TestArtifacts/LightTransport_M6C_20261127_01/standard-surface-scene";
    std::filesystem::create_directories(root);
    std::filesystem::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int exit_code = 0;
    try
    {
        TestStandardSurfaceSnapshot();
        std::ofstream report(root / "standard-surface-scene.json");
        report << "{\"passed\":true,\"checks\":" << s_checks
               << ",\"scope\":\"actual Engine Standard Lit alpha-test scene extraction; CPU texture ownership and transport hit material\"}\n";
        if (!report.good())
            throw std::runtime_error("could not write Standard Surface scene report");
        std::cout << "LightTransportStandardSurfaceSceneSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportStandardSurfaceSceneSmoke FAIL: " << error.what() << '\n';
        exit_code = 1;
    }
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return exit_code;
}
