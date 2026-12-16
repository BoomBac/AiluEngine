#include "Framework/Common/Allocator.hpp"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Math/QuaternionMatrix.h"
#include "Render/Features/Surfel/SurfelSceneGeometry.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/TransformSystem.h"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::ECS;
    using namespace Ailu::Render;
    using namespace Ailu::SceneManagement;

    void Check(bool condition, const String &message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    bool Near(float actual, float expected, float tolerance = 1.0e-4f)
    {
        return std::abs(actual - expected) <= tolerance;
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

    Ref<Mesh> MakeMesh(HeapVector<Vector3f, EMemoryTag::kResource> vertices, Vector<HeapVector<u32, EMemoryTag::kResource>> submeshes)
    {
        auto mesh = MakeRef<Mesh>("SurfelGeometrySmokeMesh");
        mesh->SetVertices(std::move(vertices));
        for (auto &indices : submeshes)
            mesh->AddSubmesh(std::move(indices));
        return mesh;
    }

    Entity AddMesh(Scene &scene, const String &name, const Guid &guid, const Ref<Mesh> &mesh,
                   const Ref<Material> &material)
    {
        const Entity entity = scene.AddObject(name, guid, true);
        auto &component = scene.GetRegister().AddComponent<StaticMeshComponent>(entity);
        component._p_mesh = mesh;
        if (material != nullptr)
            component._p_mats.push_back(material);
        scene.MarkStructureChanged();
        return entity;
    }

    void TestWorldTransformsAndWinding()
    {
        AssetSystem resources;
        Scene scene("SurfelGeometryTransformSmoke", false);
        auto mesh = MakeMesh({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {{0, 1, 2}});
        auto material = MakeRef<Material>();
        Check(material->SurfaceType() == ESurfaceType::kOpaque, "default test material must be opaque");

        const Entity rotated = AddMesh(scene, "Rotated", Guid("00000000-0000-0000-0000-000000000001"), mesh, material);
        auto *rotated_transform = scene.GetRegister().GetComponent<TransformComponent>(rotated);
        rotated_transform->SetLocalPosition({3, 4, 5});
        rotated_transform->SetLocalRotation(Quaternion::EulerAngles({0, 0, 90}));
        rotated_transform->SetLocalScale({2, 3, 1});

        const Entity mirrored = AddMesh(scene, "Mirrored", Guid("00000000-0000-0000-0000-000000000002"), mesh, material);
        auto *mirrored_transform = scene.GetRegister().GetComponent<TransformComponent>(mirrored);
        mirrored_transform->SetLocalPosition({-2, 1, 0});
        mirrored_transform->SetLocalScale({-2, 3, 1});

        UpdateTransforms(scene);
        const auto result = ExtractStaticSurfelTriangles(scene);
        Check(result._success, "scene extraction failed: " + result._error);
        Check(result._triangles.size() == 2u, "same mesh instances should each emit one world triangle");
        Check(result._stats._instances == 2u && result._stats._submeshes == 2u,
              "instance and submesh counters do not match extraction");

        const auto &rotated_triangle = result._triangles[0];
        Check(Near(rotated_triangle._a.x, 3) && Near(rotated_triangle._a.y, 4) && Near(rotated_triangle._a.z, 5),
              "rotated instance origin was not transformed");
        Check(Near(rotated_triangle._b.x, 3) && Near(rotated_triangle._b.y, 6) && Near(rotated_triangle._b.z, 5),
              "nonuniform scale and rotation were not applied to vertex positions");
        Check(Near(rotated_triangle._c.x, 0) && Near(rotated_triangle._c.y, 4) && Near(rotated_triangle._c.z, 5),
              "rotated nonuniform scale was not applied to third vertex");
        Check(Near(rotated_triangle._normal.x, 0) && Near(rotated_triangle._normal.y, 0) &&
                  Near(rotated_triangle._normal.z, 1),
              "positive-determinant geometric normal is incorrect");

        const auto &mirrored_triangle = result._triangles[1];
        Check(Near(mirrored_triangle._a.x, -2) && Near(mirrored_triangle._a.y, 1),
              "mirrored instance origin was not transformed");
        Check(Near(mirrored_triangle._normal.z, -1), "mirrored winding normal must follow transformed edge cross product");

        const auto over_budget = ExtractStaticSurfelTriangles(scene, 1u);
        Check(!over_budget._success && over_budget._triangles.empty(), "budget failure after an accepted instance must discard partial output");
        // Component storage can relocate when the second instance is added; reacquire by entity before editing.
        scene.GetRegister().GetComponent<TransformComponent>(rotated)->SetLocalPosition({4, 4, 5});
        const auto dirty_transform = ExtractStaticSurfelTriangles(scene);
        Check(!dirty_transform._success && dirty_transform._triangles.empty(),
              "dirty transform cache must fail extraction without returning partial geometry");
    }

    void TestFilteringAndInvalidGeometry()
    {
        AssetSystem resources;
        Scene scene("SurfelGeometryFilterSmoke", false);
        auto mesh = MakeMesh({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 0}},
                              {{0, 1, 2, 0, 0, 3, 0, 1, 99}, {0, 1, 2}});
        auto opaque = MakeRef<Material>();
        const Entity accepted = AddMesh(scene, "Accepted", Guid("00000000-0000-0000-0000-000000000011"), mesh, opaque);
        const Entity no_material = AddMesh(scene, "NoMaterial", Guid("00000000-0000-0000-0000-000000000012"), mesh, nullptr);
        const Entity disabled_component = AddMesh(scene, "DisabledComponent",
            Guid("00000000-0000-0000-0000-000000000014"), mesh, opaque);
        const Entity disabled_entity = AddMesh(scene, "DisabledEntity", Guid("00000000-0000-0000-0000-000000000015"),
                                               mesh, opaque);
        const Entity dynamic_entity = AddMesh(scene, "Dynamic", Guid("00000000-0000-0000-0000-000000000018"), mesh, opaque);
        scene.GetRegister().AddComponent<CRigidBody>(dynamic_entity)._motion = EPhysics3DMotion::kDynamic;
        const Entity kinematic_entity = AddMesh(scene, "Kinematic", Guid("00000000-0000-0000-0000-000000000019"), mesh,
                                                opaque);
        scene.GetRegister().AddComponent<CRigidBody>(kinematic_entity)._motion = EPhysics3DMotion::kKinematic;
        scene.GetRegister().SetComponentEnabled<StaticMeshComponent>(disabled_component, false);
        scene.SetEntityEnabled(disabled_entity, false);
        UpdateTransforms(scene);

        const auto result = ExtractStaticSurfelTriangles(scene);
        Check(result._success, "filter extraction failed: " + result._error);
        Check(result._triangles.size() == 1u, "disabled, missing-material or transparent instances leaked into output");
        Check(result._stats._invalid_indices == 1u, "invalid source index count is incorrect");
        Check(result._stats._degenerate_triangles == 1u, "zero-area triangle count is incorrect");
        Check(result._stats._unsupported_submeshes >= 2u, "missing-material submeshes were not reported");

        const auto invalid_budget = ExtractStaticSurfelTriangles(scene, 0u);
        Check(!invalid_budget._success && invalid_budget._triangles.empty(), "zero triangle budget must be rejected");
        const auto over_budget = ExtractStaticSurfelTriangles(scene, 1u);
        Check(!over_budget._success && over_budget._triangles.empty(), "triangle budget failure must return no partial geometry");
        Check(!over_budget._error.empty(), "triangle budget failure needs an actionable error");

        auto non_finite_mesh = MakeMesh({{0, 0, 0}, {1, 0, 0}, {0, std::numeric_limits<float>::quiet_NaN(), 0}},
                                        {{0, 1, 2}});
        const Entity non_finite = AddMesh(scene, "NonFinite", Guid("00000000-0000-0000-0000-000000000016"), non_finite_mesh,
                                          opaque);
        UpdateTransforms(scene);
        const auto with_non_finite = ExtractStaticSurfelTriangles(scene);
        Check(with_non_finite._success && with_non_finite._triangles.size() == 1u,
              "non-finite triangle should be skipped without invalidating valid geometry");
        Check(with_non_finite._stats._non_finite_triangles == 1u,
              "non-finite triangle counter is incorrect");
        (void)accepted;
        (void)no_material;
        (void)non_finite;
        (void)dynamic_entity;
        (void)kinematic_entity;
    }

    void TestDeterministicGuidOrdering()
    {
        AssetSystem resources;
        Scene scene("SurfelGeometryOrderingSmoke", false);
        auto mesh = MakeMesh({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {{0, 1, 2}});
        auto material = MakeRef<Material>();
        const Entity second = AddMesh(scene, "Second", Guid("00000000-0000-0000-0000-000000000022"), mesh, material);
        scene.GetRegister().GetComponent<TransformComponent>(second)->SetLocalPosition({20, 0, 0});
        const Entity first = AddMesh(scene, "First", Guid("00000000-0000-0000-0000-000000000021"), mesh, material);
        scene.GetRegister().GetComponent<TransformComponent>(first)->SetLocalPosition({10, 0, 0});
        UpdateTransforms(scene);

        const auto first_build = ExtractStaticSurfelTriangles(scene);
        const auto second_build = ExtractStaticSurfelTriangles(scene);
        Check(first_build._success && second_build._success && first_build._triangles.size() == 2u,
              "deterministic ordering fixture failed to extract");
        Check(Near(first_build._triangles[0]._a.x, 10), "extraction did not sort instances by persistent scene GUID");
        for (size_t index = 0u; index < first_build._triangles.size(); ++index)
        {
            const auto &first_triangle = first_build._triangles[index];
            const auto &second_triangle = second_build._triangles[index];
            Check(first_triangle._a == second_triangle._a && first_triangle._b == second_triangle._b &&
                      first_triangle._c == second_triangle._c && first_triangle._normal == second_triangle._normal &&
                      first_triangle._surface_id == second_triangle._surface_id,
                  "same scene produced different ordered triangle records on repeat extraction");
        }
    }
}

int main(int argc, char **argv)
{
    const std::filesystem::path artifact_dir = argc > 1 ? argv[1] : "F:/AiluEngine/TestArtifacts/SurfelSceneGeometrySmoke";
    std::filesystem::create_directories(artifact_dir);
    std::filesystem::current_path(artifact_dir);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int result = 0;
    try
    {
        TestWorldTransformsAndWinding();
        TestFilteringAndInvalidGeometry();
        TestDeterministicGuidOrdering();
        std::cout << "PASS SurfelSceneGeometrySmoke: static world-space extraction, filtering, validation and ordering\n";
    }
    catch (const std::exception &exception)
    {
        std::cerr << "FAIL SurfelSceneGeometrySmoke: " << exception.what() << '\n';
        result = 1;
    }
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
