#include "Automation/AutomationSceneService.h"
#include "Framework/Math/TransformMath.h"
#include "Framework/Math/QuaternionMatrix.h"
#include "Framework/Math/VectorMath.hpp"
#include "Render/LightTransport/CpuTraceScene.h"
#include "Render/Mesh.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Scene.h"
#include <cmath>

namespace Ailu::Editor
{
    using namespace SceneManagement;
    namespace
    {
        bool TryReadGeometryVector3(const AutomationValue &value, Vector3f &result)
        {
            if (!value.IsArray() || value.AsArray().size() != 3u)
                return false;
            const auto &array = value.AsArray();
            if (!array[0].IsNumber() || !array[1].IsNumber() || !array[2].IsNumber())
                return false;
            result = Vector3f(static_cast<f32>(array[0].AsFloat()), static_cast<f32>(array[1].AsFloat()),
                              static_cast<f32>(array[2].AsFloat()));
            return std::isfinite(result.x) && std::isfinite(result.y) && std::isfinite(result.z);
        }

        bool TryReadGeometryFloat(const AutomationObject &arguments, StringView name, f32 &result)
        {
            const auto it = arguments.find(String(name));
            if (it == arguments.end() || !it->second.IsNumber())
                return false;
            result = static_cast<f32>(it->second.AsFloat());
            return std::isfinite(result);
        }
    }

    void AutomationSceneService::RegisterGeometry(EditorAutomationRegistry &registry)
    {
        AutomationMethodDesc desc;
        desc._name = "scene.raycast";
        desc._description = "Trace the CPU triangles of one specified static Mesh entity in the authored Scene.";
        desc._permission = EAutomationPermission::kReadOnly;
        desc._run_mode = EAutomationRunMode::kEdit;
        desc._input_schema.AddParam("scene_guid", "Expected active Scene GUID.", EAutomationValueType::kGuid, true);
        desc._input_schema.AddParam("expected_scene_revision", "Expected Scene edit revision.", EAutomationValueType::kInteger, true);
        desc._input_schema.AddParam("ground_entity_guid", "The only entity tested.", EAutomationValueType::kGuid, true);
        desc._input_schema.AddParam("origin", "World-space ray origin in meters.", EAutomationValueType::kVector, true);
        desc._input_schema.AddParam("direction", "Unit world-space ray direction.", EAutomationValueType::kVector, true);
        desc._input_schema.AddParam("max_distance", "Maximum ray distance in meters.", EAutomationValueType::kFloat, true);
        registry.Register("scene.raycast", std::move(desc), HandleRaycast);
    }

    AutomationResult AutomationSceneService::HandleRaycast(EditorAutomationContext &, const AutomationObject &arguments)
    {
        using namespace Render::LightTransport;
        Scene *scene = SceneMgr::Get().ActiveScene();
        if (!scene)
            return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "no scene is open");
        const Guid scene_guid(arguments.at("scene_guid").AsString());
        const auto &revision = arguments.at("expected_scene_revision");
        if (!scene_guid.IsValid() || !revision.IsInt() || revision.AsInt() < 0)
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "A Scene GUID and nonnegative revision are required");
        if (scene->AssetGuid() != scene_guid || scene->EditRevision() != revision.AsUInt())
            return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Scene identity or revision changed");
        const Guid ground_guid(arguments.at("ground_entity_guid").AsString());
        const auto entity = scene->FindEntity(ground_guid);
        if (!ground_guid.IsValid() || entity == ECS::kInvalidEntity || scene->IsEntityPendingDelete(entity) || !scene->IsEntityEnabled(entity))
            return AutomationResult::Fail(AutomationErrors::kEntityNotFound, "Specified ground entity is unavailable");
        auto &registry = scene->GetRegister();
        const auto *component = registry.GetComponent<ECS::StaticMeshComponent>(entity);
        if (!component || !component->_p_mesh)
            return AutomationResult::Fail(AutomationErrors::kComponentNotFound, "Ground requires an existing static Mesh snapshot");

        Vector3f origin, direction;
        f32 max_distance = 0.0f;
        if (!TryReadGeometryVector3(arguments.at("origin"), origin) || !TryReadGeometryVector3(arguments.at("direction"), direction) ||
            !TryReadGeometryFloat(arguments, "max_distance", max_distance) || max_distance <= 0.0f || max_distance > 100000.0f ||
            std::abs(Math::SqrMagnitude(direction) - 1.0f) > 0.001f)
            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Ray requires finite vectors, unit direction and distance in (0, 100000]");

        // Compose authored local transforms now, including ancestors, so a dirty cached world matrix cannot shift the query.
        Matrix4x4f world = Matrix4x4f::Identity();
        auto current = entity;
        size_t depth = 0u;
        while (current != ECS::kInvalidEntity)
        {
            const auto *transform = registry.GetComponent<ECS::TransformComponent>(current);
            const auto *hierarchy = registry.GetComponent<ECS::CHierarchy>(current);
            if (!transform || !hierarchy || ++depth > 1024u)
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Ground hierarchy is invalid or too deep");
            const auto &local = transform->_local_transform;
            world = world * (Math::MatrixScale(local._scale) * Math::QuaternionToMatrix(local._rotation) * Math::MatrixTranslation(local._position));
            current = hierarchy->_parent;
        }
        const auto vertices = component->_p_mesh->GetVertices();
        constexpr size_t kMaxTriangles = 65536u;
        Vector<CpuTraceTriangle> triangles;
        for (u16 submesh = 0u; submesh < component->_p_mesh->SubmeshCount(); ++submesh)
        {
            const auto indices = component->_p_mesh->GetIndices(submesh);
            if (indices.size() % 3u != 0u || indices.size() / 3u > kMaxTriangles - triangles.size())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Ground Mesh exceeds the triangle budget or has invalid indices");
            for (size_t index = 0u; index < indices.size(); index += 3u)
            {
                CpuTraceTriangle triangle;
                for (size_t corner = 0u; corner < 3u; ++corner)
                {
                    if (indices[index + corner] >= vertices.size())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Ground Mesh has an invalid vertex index");
                    triangle._positions[corner] = Math::TransformCoord(world, vertices[indices[index + corner]]);
                }
                const auto normal = Math::CrossProduct(triangle._positions[1] - triangle._positions[0],
                                                       triangle._positions[2] - triangle._positions[0]);
                const f32 length_squared = Math::SqrMagnitude(normal);
                if (!std::isfinite(length_squared))
                    return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Ground Mesh contains nonfinite geometry");
                if (length_squared <= 1e-20f)
                    continue;
                for (auto &corner_normal : triangle._normals)
                    corner_normal = Math::Normalize(normal);
                triangle._submesh_index = submesh;
                triangle._triangle_index = static_cast<u32>(index / 3u);
                triangles.push_back(triangle);
            }
        }
        if (triangles.empty())
            return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "Ground Mesh has no usable CPU triangles");
        CpuTraceScene trace;
        String error;
        CpuTraceSceneInput input;
        input._triangles = triangles;
        input._snapshot_revision = scene->EditRevision();
        if (!trace.Build(input, error))
            return AutomationResult::Fail(AutomationErrors::kCommandFailed, error);
        CpuTraceRay ray;
        ray._origin = origin;
        ray._direction = direction;
        ray._t_max = max_distance;
        CpuTraceHit hit;
        const bool found = trace.TraceClosest(ray, hit);
        AutomationObject result{{"hit", AutomationValue(found)}, {"scene_guid", AutomationValue(scene_guid.ToString())},
            {"scene_edit_revision", AutomationValue(scene->EditRevision())}, {"entity_guid", AutomationValue(ground_guid.ToString())},
            {"precision", AutomationValue("triangle")}};
        if (found)
        {
            CpuTraceSurface surface;
            if (!trace.LoadSurface(ray, hit, surface))
                return AutomationResult::Fail(AutomationErrors::kCommandFailed, "Ground hit surface could not be resolved");
            const auto vector_value = [](const Vector3f &value)
            {
                return AutomationValue(AutomationArray{AutomationValue(value.x), AutomationValue(value.y), AutomationValue(value.z)});
            };
            result.emplace("point", vector_value(surface._world_position));
            result.emplace("normal", vector_value(surface._geometric_normal));
            result.emplace("distance", AutomationValue(hit._t));
        }
        return AutomationResult::Ok(AutomationValue(std::move(result)));
    }

}
