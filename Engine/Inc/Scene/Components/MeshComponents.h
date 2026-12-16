#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Vector.hpp"
#include "Framework/Core/ReflectionMacros.h"

namespace Ailu
{
    namespace Render
    {
        class Mesh;
        class SkeletonMesh;
        class Material;
    }
}

#include "generated/MeshComponents.gen.h"

namespace Ailu
{
    namespace ECS
    {
        using Math::Matrix4x4f;
        using Math::Vector3f;

        AENUM()
        enum class EMotionVectorType
        {
            kCameraOnly,
            kPerObject,
            kForceZero
        };

        struct AILU_API StaticMeshComponent
        {
            DECLARE_COMPONENT(StaticMeshComponent, "Ailu.ECS.StaticMeshComponent")
            // Instance-selected exact version, replaced explicitly by Scene restore/editor assignment; never a Registry current mirror.
            Ref<Render::Mesh> _p_mesh;
            Guid _mesh_guid = Guid::EmptyGuid();
            Vector<Ref<Render::Material>> _p_mats;
            Vector<Guid> _material_guids;
            Vector<AABB> _transformed_aabbs;
            const Render::Mesh *_cached_bounds_mesh = nullptr;
            u64 _cached_bounds_render_version = 0u;
            u64 _cached_inv_render_version = 0u;
            Matrix4x4f _cached_world_to_local = Matrix4x4f::Identity();
            Vector3f _cached_inv_scale = Vector3f::kOne;
            EMotionVectorType _motion_vector_type = EMotionVectorType::kPerObject;
        };

        struct AILU_API CSkeletonMesh
        {
            DECLARE_COMPONENT(CSkeletonMesh, "Ailu.ECS.CSkeletonMesh")
            // Instance-selected exact version; animation binding and GPU geometry must use this same immutable selection.
            Ref<Render::SkeletonMesh> _p_mesh;
            Guid _mesh_guid = Guid::EmptyGuid();
            Vector<Ref<Render::Material>> _p_mats;
            Vector<Guid> _material_guids;
            Vector<AABB> _transformed_aabbs;
            EMotionVectorType _motion_vector_type = EMotionVectorType::kPerObject;
        };
    }// namespace ECS
}// namespace Ailu
