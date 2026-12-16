#include "Render/Features/Surfel/SurfelSceneGeometry.h"

#include "Framework/Math/TransformMath.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/Physics3DComponents.h"

#include <algorithm>
#include <cmath>

namespace Ailu::Render
{
    SurfelSceneGeometry ExtractStaticSurfelTriangles(const SceneManagement::Scene &scene, u32 max_triangles)
    {
        SurfelSceneGeometry result;
        auto fail = [&result](const char *message)
        {
            result._error = message;
            result._triangles.clear();
            return std::move(result);
        };
        if (max_triangles == 0u)
            return fail("Source triangle budget must be positive");

        const auto &registry = scene.GetRegister();
        struct Instance
        {
            ECS::Entity _entity;
            const ECS::StaticMeshComponent *_mesh;
            String _guid;
        };
        std::vector<Instance> instances;
        u32 component_index = 0u;
        for (const auto &component : registry.View<ECS::StaticMeshComponent>())
        {
            const ECS::Entity entity = registry.GetEntity<ECS::StaticMeshComponent>(component_index++);
            const auto *rigid_body = registry.GetComponent<ECS::CRigidBody>(entity);
            if (!scene.IsEntityEnabled(entity) || !registry.IsComponentEnabled<ECS::StaticMeshComponent>(entity) || !component._p_mesh ||
                (rigid_body != nullptr && registry.IsComponentEnabled<ECS::CRigidBody>(entity) && rigid_body->_motion != EPhysics3DMotion::kStatic))
            {
                ++result._stats._skipped_instances;
                continue;
            }
            const auto *guid = scene.FindEntityGuid(entity);
            instances.push_back({entity, &component, guid != nullptr ? guid->ToString() : String{}});
        }
        std::sort(instances.begin(), instances.end(), [](const Instance &a, const Instance &b)
        {
            return a._guid != b._guid ? a._guid < b._guid : a._entity < b._entity;
        });

        u32 surface_id = 0u;
        for (const auto &instance : instances)
        {
            const auto *transform = registry.GetComponent<ECS::TransformComponent>(instance._entity);
            if (transform == nullptr)
            {
                ++result._stats._skipped_instances;
                continue;
            }
            if (transform->_world_dirty)
                return fail("Transform cache is dirty; rebuild after the scene transform update");
            const auto &mesh = *instance._mesh->_p_mesh;
            const auto vertices = mesh.GetVertices();
            if (vertices.empty() && mesh.GetVertexCount() != 0u)
                return fail("Mesh CPU vertices are unavailable");
            const auto &world_matrix = transform->GetWorldMatrix();
            ++result._stats._instances;
            for (u16 submesh_index = 0u; submesh_index < mesh.SubmeshCount(); ++submesh_index)
            {
                ++surface_id;
                const auto &materials = instance._mesh->_p_mats;
                if (materials.size() <= submesh_index || !materials[submesh_index] ||
                    materials[submesh_index]->SurfaceType() != ESurfaceType::kOpaque)
                {
                    ++result._stats._unsupported_submeshes;
                    continue;
                }
                ++result._stats._submeshes;
                const auto indices = mesh.GetIndices(submesh_index);
                if (indices.size() % 3u != 0u)
                {
                    ++result._stats._unsupported_submeshes;
                    continue;
                }
                if (indices.size() / 3u > max_triangles - result._stats._source_triangles)
                    return fail("Source triangle budget exceeded; no partial geometry committed");
                for (size_t index = 0u; index < indices.size(); index += 3u)
                {
                    ++result._stats._source_triangles;
                    if (indices[index] >= vertices.size() || indices[index + 1u] >= vertices.size() || indices[index + 2u] >= vertices.size())
                    {
                        ++result._stats._invalid_indices;
                        continue;
                    }
                    SurfaceTriangle triangle;
                    triangle._a = TransformCoord(world_matrix, vertices[indices[index]]);
                    triangle._b = TransformCoord(world_matrix, vertices[indices[index + 1u]]);
                    triangle._c = TransformCoord(world_matrix, vertices[indices[index + 2u]]);
                    auto finite = [](const Vector3f &point) { return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z); };
                    if (!finite(triangle._a) || !finite(triangle._b) || !finite(triangle._c))
                    {
                        ++result._stats._non_finite_triangles;
                        continue;
                    }
                    // Double intermediates preserve very small valid triangles and avoid overflow for finite float positions.
                    const double ab_x = double(triangle._b.x) - triangle._a.x, ab_y = double(triangle._b.y) - triangle._a.y;
                    const double ab_z = double(triangle._b.z) - triangle._a.z, ac_x = double(triangle._c.x) - triangle._a.x;
                    const double ac_y = double(triangle._c.y) - triangle._a.y, ac_z = double(triangle._c.z) - triangle._a.z;
                    const double nx = ab_y * ac_z - ab_z * ac_y, ny = ab_z * ac_x - ab_x * ac_z, nz = ab_x * ac_y - ab_y * ac_x;
                    const double normal_sq = nx * nx + ny * ny + nz * nz;
                    const double relative_area_sq = (ab_x * ab_x + ab_y * ab_y + ab_z * ab_z) * (ac_x * ac_x + ac_y * ac_y + ac_z * ac_z);
                    constexpr double kDegenerateRelativeAreaSq = 1e-24;
                    if (normal_sq <= kDegenerateRelativeAreaSq * relative_area_sq)
                    {
                        ++result._stats._degenerate_triangles;
                        continue;
                    }
                    const double inverse_length = 1.0 / std::sqrt(normal_sq);
                    triangle._normal = Vector3f(f32(nx * inverse_length), f32(ny * inverse_length), f32(nz * inverse_length));
                    triangle._surface_id = surface_id;
                    result._triangles.push_back(triangle);
                }
            }
        }
        result._success = true;
        return result;
    }
}
