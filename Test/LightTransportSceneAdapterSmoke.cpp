#include "Render/Shader.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/LightTransport/CpuTraceSceneAdapter.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/TransformSystem.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::ECS;
    using namespace Ailu::Render;
    using namespace Ailu::SceneManagement;
    namespace LT = Ailu::Render::LightTransport;
    using EngineMaterial = Ailu::Render::Material;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    bool Near(float actual, float expected, float tolerance = 1e-4f)
    {
        return std::isfinite(actual) && std::abs(actual - expected) <= tolerance;
    }

    class FixtureStandardShader final : public Shader
    {
    public:
        FixtureStandardShader()
        {
            Name("defered_standard_lit");
            ShaderPass pass{};
            pass._index = 0u;
            pass._name = "CPU Reference Fixture";
            pass._render_queue = Shader::kRenderQueueOpaque;
            pass._variants.emplace(0u, ShaderPass::PassVariant{});
            AddColor(pass, StandardMaterialProperty::kAlbedo._value_name, {0.8f, 0.4f, 0.2f, 1.0f});
            AddColor(pass, StandardMaterialProperty::kEmission._value_name, {0.0f, 0.0f, 0.0f, 1.0f});
            AddScalar(pass, StandardMaterialProperty::kRoughness._value_name, 0.4f);
            AddScalar(pass, StandardMaterialProperty::kMetallic._value_name, 0.15f);
            AddScalar(pass, "_Anisotropy", 0.0f);
            AddScalar(pass, "_Transmission", 0.0f);
            _passes.push_back(std::move(pass));
        }

    private:
        static void AddColor(ShaderPass &pass, const String &name, const Vector4f &value)
        {
            pass._shader_prop_infos.emplace_back(name, name, EShaderPropertyType::kColor, value);
        }

        static void AddScalar(ShaderPass &pass, const String &name, float value)
        {
            pass._shader_prop_infos.emplace_back(name, name, EShaderPropertyType::kRange, Vector4f(value, 0.0f, 0.0f, 0.0f));
        }
    };

    Ref<EngineMaterial> MakeFixtureMaterial(const Ref<FixtureStandardShader> &shader, float transmission = 0.0f)
    {
        auto material = MakeRef<EngineMaterial>(shader.get(), "LightTransportSceneAdapterSmoke");
        if (transmission > 0.0f)
            material->GetShaderProperty("_Transmission")->SetValue(transmission);
        return material;
    }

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

    Ref<Mesh> MakeTriangleMesh()
    {
        auto mesh = MakeRef<Mesh>("LightTransportSceneAdapterSmokeMesh");
        mesh->SetVertices(HeapVector<Vector3f, EMemoryTag::kResource>{{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}});
        mesh->SetNormals(HeapVector<Vector3f, EMemoryTag::kResource>{{0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}});
        mesh->SetUVs(HeapVector<Vector2f, EMemoryTag::kResource>{{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}});
        mesh->AddSubmesh(HeapVector<u32, EMemoryTag::kResource>{0u, 1u, 2u});
        return mesh;
    }

    Entity AddMesh(Scene &scene, const String &name, const Guid &guid, const Ref<Mesh> &mesh,
                   const Ref<EngineMaterial> &material)
    {
        const Entity entity = scene.AddObject(name, guid, true);
        auto &component = scene.GetRegister().AddComponent<StaticMeshComponent>(entity);
        component._p_mesh = mesh;
        component._p_mats.push_back(material);
        component._material_guids.push_back(Guid::Generate());
        scene.MarkStructureChanged();
        return entity;
    }

    void WriteReport(const std::filesystem::path &path, const LT::CpuTraceSceneSnapshot &snapshot)
    {
        std::ofstream report(path, std::ios::out | std::ios::trunc);
        Require(report.good(), "could not write adapter metrics");
        report << "{\n"
               << "  \"success\": " << (snapshot._success ? "true" : "false") << ",\n"
               << "  \"snapshot_revision\": " << snapshot._scene.SnapshotRevision() << ",\n"
               << "  \"instances\": " << snapshot._stats._instances << ",\n"
               << "  \"submeshes\": " << snapshot._stats._submeshes << ",\n"
               << "  \"triangles\": " << snapshot._stats._triangles << ",\n"
               << "  \"lights\": " << snapshot._stats._lights << ",\n"
               << "  \"bvh_nodes\": " << snapshot._stats._bvh_nodes << ",\n"
               << "  \"snapshot_bytes\": " << snapshot._stats._snapshot_bytes << ",\n"
               << "  \"build_ms\": " << snapshot._stats._build_ms << ",\n"
               << "  \"profile\": \"static opaque Standard Lit without textures, transmission, emissive triangles or environment\",\n"
               << "  \"light_selection\": \"uniform CPU PMF; no power-weighted GPU parity claimed\"\n}\n";
        Require(report.good(), "failed writing adapter metrics");
    }

    void TestRealSceneSnapshot(const std::filesystem::path &artifact_root)
    {
        AssetSystem resources;
        Scene scene("LightTransportSceneAdapterSmoke", false);
        auto shader = MakeRef<FixtureStandardShader>();
        auto material = MakeFixtureMaterial(shader);
        auto mesh = MakeTriangleMesh();

        const Entity first = AddMesh(scene, "First", Guid("00000000-0000-0000-0000-000000000031"), mesh, material);
        auto *first_transform = scene.GetRegister().GetComponent<TransformComponent>(first);
        first_transform->SetLocalPosition({3.0f, 4.0f, 5.0f});
        first_transform->SetLocalScale({2.0f, 3.0f, 1.0f});

        const Entity mirrored = AddMesh(scene, "Mirrored", Guid("00000000-0000-0000-0000-000000000032"), mesh, material);
        auto *mirrored_transform = scene.GetRegister().GetComponent<TransformComponent>(mirrored);
        mirrored_transform->SetLocalPosition({-2.0f, 1.0f, 0.0f});
        mirrored_transform->SetLocalScale({-2.0f, 3.0f, 1.0f});

        const Entity light_entity = scene.AddObject("PointLight", Guid("00000000-0000-0000-0000-000000000033"), true);
        auto &light = scene.GetRegister().AddComponent<LightComponent>(light_entity);
        light._type = ELightType::kPoint;
        light._light._intensity = 10.0f;
        light._light._light_pos = Vector4f(101.0f, 102.0f, 103.0f, 1.0f); // stale cache must not be consumed.
        scene.GetRegister().GetComponent<TransformComponent>(light_entity)->SetLocalPosition({1.0f, 2.0f, 3.0f});
        scene.MarkStructureChanged();
        UpdateTransforms(scene);

        const auto snapshot = LT::BuildCpuTraceSceneSnapshot(scene);
        Require(snapshot._success, snapshot._error.c_str());
        Require(snapshot._stats._instances == 2u && snapshot._stats._submeshes == 2u && snapshot._stats._triangles == 2u,
                "static scene instance/submesh/triangle counters are incorrect");
        Require(snapshot._stats._bvh_nodes > 0u && snapshot._stats._snapshot_bytes > 0u && snapshot._stats._build_ms >= 0.0,
                "snapshot build metrics are incomplete");
        Require(snapshot._primitive_guids.size() == 2u && snapshot._material_guids.size() == 1u && snapshot._light_guids.size() == 1u,
                "snapshot GUID maps do not cover primitive/material/light IDs");
        Require(snapshot._primitive_guids[0] == Guid("00000000-0000-0000-0000-000000000031") &&
                    snapshot._primitive_guids[1] == Guid("00000000-0000-0000-0000-000000000032"),
                "primitive identity order is not stable GUID order");
        Require(snapshot._scene.Materials().size() == 1u && Near(snapshot._scene.Materials()[0]._albedo.x, 0.8f) &&
                    Near(snapshot._scene.Materials()[0]._roughness, 0.4f) && Near(snapshot._scene.Materials()[0]._metallic, 0.15f),
                "CPU material values did not come from the active owned material properties");

        const auto triangles = snapshot._scene.Triangles();
        Require(Near(triangles[0]._positions[0].x, 3.0f) && Near(triangles[0]._positions[0].y, 4.0f) &&
                    Near(triangles[0]._positions[1].x, 5.0f) && Near(triangles[0]._positions[2].y, 7.0f) &&
                    triangles[0]._normals[0].z > 0.999f,
                "positive nonuniform transform snapshot is incorrect");
        Require(Near(triangles[1]._positions[0].x, -2.0f) && triangles[1]._normals[0].z < -0.999f,
                "negative determinant normal/winding was not preserved");

        const auto lights = snapshot._scene.Lights();
        Require(lights.size() == 1u && Near(lights[0]._position.x, 1.0f) && Near(lights[0]._position.y, 2.0f) &&
                    Near(lights[0]._position.z, 3.0f) && lights[0]._position.x != light._light._light_pos.x &&
                    lights[0]._selection_pmf == 1.0f && lights[0]._radiance.x > 0.0f,
                "light snapshot must use synchronized transform and explicit uniform CPU selection PMF");

        LT::CpuTraceRay ray;
        ray._origin = Vector3f(3.5f, 4.5f, 7.0f);
        ray._direction = Vector3f(0.0f, 0.0f, -1.0f);
        ray._t_min = 0.0f;
        ray._t_max = 10.0f;
        LT::CpuTraceHit hit;
        Require(snapshot._scene.TraceClosest(ray, hit) && hit._primitive_index == 0u && hit._front_face,
                "real Scene snapshot did not answer the CPU closest query");
        LT::CpuTraceSurface surface;
        Require(snapshot._scene.LoadSurface(ray, hit, surface) && surface._shading_normal.z > 0.999f &&
                    Near(surface._uv.x, 0.25f) && Near(surface._uv.y, 1.0f / 6.0f),
                "real Scene snapshot did not restore transformed surface and UVs");

        mesh->SetNormals(HeapVector<Vector3f, EMemoryTag::kResource>(3u, Math::Normalize(Vector3f(1.0f, 1.0f, 1.0f))));
        const auto tilted_snapshot = LT::BuildCpuTraceSceneSnapshot(scene);
        Require(tilted_snapshot._success, tilted_snapshot._error.c_str());
        const auto tilted_triangles = tilted_snapshot._scene.Triangles();
        Require(Near(tilted_triangles[0]._normals[0].x, 3.0f / 7.0f) &&
                    Near(tilted_triangles[0]._normals[0].y, 2.0f / 7.0f) && Near(tilted_triangles[0]._normals[0].z, 6.0f / 7.0f) &&
                    Near(tilted_triangles[1]._normals[0].x, 3.0f / 7.0f) &&
                    Near(tilted_triangles[1]._normals[0].y, -2.0f / 7.0f) && Near(tilted_triangles[1]._normals[0].z, -6.0f / 7.0f),
                "oblique normals must use inverse-transpose scaling and negative-determinant winding");
        Require(tilted_snapshot._scene.SnapshotRevision() != snapshot._scene.SnapshotRevision() &&
                    snapshot._scene.Triangles()[0]._normals[0].z > 0.999f,
                "mesh stream edits must change the extraction token while the old snapshot remains immutable");
        scene.GetRegister().GetComponent<LightComponent>(light_entity)->_light._light_color = Color(0.2f, 0.3f, 0.4f, 1.0f);
        const auto recolored_snapshot = LT::BuildCpuTraceSceneSnapshot(scene);
        Require(recolored_snapshot._success && recolored_snapshot._scene.SnapshotRevision() != tilted_snapshot._scene.SnapshotRevision() &&
                    Near(recolored_snapshot._scene.Lights()[0]._radiance.x, lights[0]._radiance.x * 0.2f),
                "light color edits must change the owned light snapshot and extraction token");

        WriteReport(artifact_root / "scene-snapshot-metrics.json", snapshot);
        std::cout << "LightTransportSceneAdapterSmoke PASS triangles=" << snapshot._stats._triangles
                  << " nodes=" << snapshot._stats._bvh_nodes << " bytes=" << snapshot._stats._snapshot_bytes
                  << " build_ms=" << snapshot._stats._build_ms << '\n';
    }

    void TestUnsupportedProfiles()
    {
        AssetSystem resources;
        auto shader = MakeRef<FixtureStandardShader>();
        auto mesh = MakeTriangleMesh();
        {
            Scene scene("LightTransportUnresolvedTextureReject", false);
            auto material = MakeFixtureMaterial(shader);
            material->SetTextureGuid(StandardMaterialProperty::kAlbedo._tex_name,
                                     Guid("00000000-0000-0000-0000-000000000099"));
            AddMesh(scene, "UnresolvedTexture", Guid("00000000-0000-0000-0000-000000000040"), mesh, material);
            UpdateTransforms(scene);
            const auto result = LT::BuildCpuTraceSceneSnapshot(scene);
            Require(!result._success && result._error.find("texture") != String::npos,
                    "CPU profile must reject unresolved texture dependencies rather than sampling white");
        }
        {
            Scene scene("LightTransportTransmissionReject", false);
            AddMesh(scene, "Transmissive", Guid("00000000-0000-0000-0000-000000000041"), mesh,
                    MakeFixtureMaterial(shader, 0.5f));
            UpdateTransforms(scene);
            const auto result = LT::BuildCpuTraceSceneSnapshot(scene);
            Require(!result._success && result._error.find("transmissive") != String::npos,
                    "CPU profile silently accepted transmission");
        }
        {
            Scene scene("LightTransportDynamicReject", false);
            const Entity entity = AddMesh(scene, "Dynamic", Guid("00000000-0000-0000-0000-000000000042"), mesh,
                                         MakeFixtureMaterial(shader));
            scene.GetRegister().AddComponent<CRigidBody>(entity)._motion = EPhysics3DMotion::kDynamic;
            scene.MarkStructureChanged();
            UpdateTransforms(scene);
            const auto result = LT::BuildCpuTraceSceneSnapshot(scene);
            Require(!result._success && result._error.find("dynamic") != String::npos,
                    "CPU profile silently omitted dynamic occluding geometry");
        }
    }
}

int main(int argc, char **argv)
{
    const std::filesystem::path artifact_root = argc > 1 ? argv[1] :
        "F:/AiluEngine/TestArtifacts/LightTransport_M2_20261126";
    std::filesystem::create_directories(artifact_root);
    std::filesystem::current_path(artifact_root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int exit_code = 0;
    try
    {
        TestRealSceneSnapshot(artifact_root);
        TestUnsupportedProfiles();
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportSceneAdapterSmoke FAIL: " << error.what() << '\n';
        exit_code = 1;
    }
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return exit_code;
}
