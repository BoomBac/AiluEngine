#pragma once

#include "Framework/Math/BVHBuilder.h"
#include "Render/LightTransport/TransportMath.h"

#include <cstddef>
#include <limits>
#include <span>

namespace Ailu::Render::LightTransport
{
    inline constexpr UInt kNoCpuTraceMaterial = 0xffffffffu;

    struct CpuTraceRay
    {
        Vec3 _origin = Vec3::kZero;
        Vec3 _direction = Vec3(0.0f, 0.0f, 1.0f);
        float _t_min = 0.0f;
        float _t_max = std::numeric_limits<float>::infinity();
        UInt _mask = 0xffffffffu;
    };

    struct CpuTraceTriangle
    {
        Vec3 _positions[3]{};
        Vec3 _normals[3]{};
        Vec2 _uvs[3]{};
        UInt _primitive_index = 0u;
        UInt _submesh_index = 0u;
        UInt _triangle_index = 0u;
        UInt _material_index = kNoCpuTraceMaterial;
        UInt _mask = 0xffffffffu;
    };

    struct CpuTraceMaterial
    {
        Vec3 _albedo = Vec3(1.0f, 1.0f, 1.0f);
        Vec3 _emission = Vec3(0.0f, 0.0f, 0.0f);
        float _roughness = 0.5f;
        float _metallic = 0.0f;
        bool _is_opaque = true;
        bool _has_textures = false;
        bool _has_transmission = false;
    };

    enum class CpuTraceLightType : UInt
    {
        kDirectional = 0u,
        kPoint = 1u,
        kSpot = 2u,
        kRectangle = 3u,
        kTriangle = 4u
    };

    struct CpuTraceLight
    {
        UInt _id = 0u;
        CpuTraceLightType _type = CpuTraceLightType::kPoint;
        Vec3 _position = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _direction = Vec3(0.0f, 0.0f, -1.0f);
        Vec3 _radiance = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _shape_u = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _shape_v = Vec3(0.0f, 0.0f, 0.0f);
        float _range = 0.0f;
        float _radius_or_sun_angle = 0.01f;
        float _spot_angle_scale = 0.0f;
        float _spot_angle_offset = 0.0f;
        float _selection_pmf = 0.0f;
        UInt _mask = 0xffffffffu;
        bool _is_double_sided = false;
    };

    struct CpuTraceSceneInput
    {
        std::span<const CpuTraceTriangle> _triangles;
        std::span<const CpuTraceMaterial> _materials;
        std::span<const CpuTraceLight> _lights;
        u64 _snapshot_revision = 0u;
    };

    struct CpuTraceHit
    {
        float _t = std::numeric_limits<float>::infinity();
        Vec2 _barycentrics = Vec2(0.0f, 0.0f);
        UInt _primitive_index = 0u;
        UInt _submesh_index = 0u;
        UInt _triangle_index = 0u;
        UInt _material_index = 0u;
        UInt _source_triangle_index = 0u;
        u64 _snapshot_revision = 0u;
        bool _front_face = false;
    };

    struct CpuTraceSurface
    {
        Vec3 _world_position = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _geometric_normal = Vec3(0.0f, 0.0f, 1.0f);
        Vec3 _shading_normal = Vec3(0.0f, 0.0f, 1.0f);
        Vec2 _uv = Vec2(0.0f, 0.0f);
        UInt _primitive_index = 0u;
        UInt _submesh_index = 0u;
        UInt _triangle_index = 0u;
        UInt _material_index = 0u;
        bool _front_face = false;
    };

    class AILU_API CpuTraceScene
    {
    public:
        bool Build(const CpuTraceSceneInput &input, String &error);

        bool TraceClosest(const CpuTraceRay &ray, CpuTraceHit &hit) const;
        bool TraceAny(const CpuTraceRay &ray) const;
        bool LoadSurface(const CpuTraceRay &ray, const CpuTraceHit &hit, CpuTraceSurface &surface) const;

        std::span<const CpuTraceTriangle> Triangles() const { return _triangles; }
        std::span<const CpuTraceMaterial> Materials() const { return _materials; }
        std::span<const CpuTraceLight> Lights() const { return _lights; }
        std::span<const BVHNode> BvhNodes() const { return _bvh_nodes; }
        std::span<const u32> ReorderedIndices() const { return _reordered_indices; }
        u64 SnapshotRevision() const { return _snapshot_revision; }
        bool IsBuilt() const { return _built; }
        size_t TriangleCount() const { return _triangles.size(); }
        size_t BvhNodeCount() const { return _bvh_nodes.size(); }
        u32 MaximumBvhDepth() const { return _maximum_bvh_depth; }

    private:
        bool Trace(const CpuTraceRay &ray, CpuTraceHit *closest_hit) const;

        Vector<CpuTraceTriangle> _triangles;
        Vector<CpuTraceMaterial> _materials;
        Vector<CpuTraceLight> _lights;
        Vector<BVHNode> _bvh_nodes;
        Vector<u32> _reordered_indices;
        u64 _snapshot_revision = 0u;
        u32 _maximum_bvh_depth = 0u;
        bool _built = false;
    };
}
