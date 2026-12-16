#pragma once

#include "Framework/Math/BVHNode.h"
#include "Render/LightTransport/TransportMath.h"
#include "Render/LightTransport/CpuTextureSnapshot.h"
#include "../../../Res/Shaders/hlsl/light_transport/material_eval.hlsli"
#include "../../../Res/Shaders/hlsl/material_uv.hlsli"

#include <cstddef>
#include <limits>
#include <span>

namespace Ailu::Render::LightTransport
{
    inline constexpr uint kNoCpuTraceMaterial = 0xffffffffu;
    inline constexpr uint kNoCpuTraceTexture = 0xffffffffu;

    enum class CpuTraceSceneProfile : uint { kUntexturedOpaque, kTexturedOpaque, kStandardSurface };
    enum class CpuTraceEmitterMembership : uint { kInferFromMaterial, kIncluded, kExcluded };

    struct CpuMaterialTextureBinding
    {
        uint _texture_index = kNoCpuTraceTexture;
        CpuTextureSampler _sampler;
        float4 _uv_transform = float4(1.0f, 1.0f, 0.0f, 0.0f);
    };

    struct CpuTraceRay
    {
        float3 _origin = float3::kZero;
        float3 _direction = float3(0.0f, 0.0f, 1.0f);
        float _t_min = 0.0f;
        float _t_max = std::numeric_limits<float>::infinity();
        uint _mask = 0xffffffffu;
    };

    struct CpuTraceTriangle
    {
        float3 _positions[3]{};
        float3 _normals[3]{};
        float2 _uvs[3]{};
        uint _primitive_index = 0u;
        uint _submesh_index = 0u;
        uint _triangle_index = 0u;
        uint _material_index = kNoCpuTraceMaterial;
        uint _mask = 0xffffffffu;
        CpuTraceEmitterMembership _emitter_membership = CpuTraceEmitterMembership::kInferFromMaterial;
    };

    struct CpuTraceMaterial
    {
        float3 _albedo = float3(1.0f, 1.0f, 1.0f);
        float3 _emission = float3(0.0f, 0.0f, 0.0f);
        float _roughness = 0.5f;
        float _metallic = 0.0f;
        float _opacity = 1.0f;
        float _ior = 1.5f;
        float _transmission = 0.0f;
        float _anisotropy = 0.0f;
        float3 _sigma_a = float3(0.0f, 0.0f, 0.0f);
        bool _alpha_blend = false;
        bool _is_opaque = true;
        bool _has_textures = false;
        bool _has_transmission = false;
        CpuMaterialTextureBinding _albedo_texture;
        CpuMaterialTextureBinding _roughness_texture;
        CpuMaterialTextureBinding _metallic_texture;
        CpuMaterialTextureBinding _emission_texture;
    };

    enum class CpuTraceLightType : uint
    {
        kDirectional = 0u,
        kPoint = 1u,
        kSpot = 2u,
        kRectangle = 3u,
        kTriangle = 4u
    };

    struct CpuTraceLight
    {
        uint _id = 0u;
        CpuTraceLightType _type = CpuTraceLightType::kPoint;
        float3 _position = float3(0.0f, 0.0f, 0.0f);
        float3 _direction = float3(0.0f, 0.0f, -1.0f);
        float3 _radiance = float3(0.0f, 0.0f, 0.0f);
        float3 _shape_u = float3(0.0f, 0.0f, 0.0f);
        float3 _shape_v = float3(0.0f, 0.0f, 0.0f);
        float _range = 0.0f;
        float _radius_or_sun_angle = 0.01f;
        float _spot_angle_scale = 0.0f;
        float _spot_angle_offset = 0.0f;
        float _selection_pmf = 0.0f;
        uint _mask = 0xffffffffu;
        bool _is_double_sided = false;
    };

    struct CpuTraceSceneInput
    {
        std::span<const CpuTraceTriangle> _triangles;
        std::span<const CpuTraceMaterial> _materials;
        std::span<const CpuTraceLight> _lights;
        u64 _snapshot_revision = 0u;
        std::span<const CpuTextureSnapshot> _textures;
        CpuTraceSceneProfile _profile = CpuTraceSceneProfile::kUntexturedOpaque;
    };

    struct CpuTraceHit
    {
        float _t = std::numeric_limits<float>::infinity();
        float2 _barycentrics = float2(0.0f, 0.0f);
        uint _primitive_index = 0u;
        uint _submesh_index = 0u;
        uint _triangle_index = 0u;
        uint _material_index = 0u;
        uint _source_triangle_index = 0u;
        u64 _snapshot_revision = 0u;
        bool _front_face = false;
    };

    struct CpuTraceSurface
    {
        float3 _world_position = float3(0.0f, 0.0f, 0.0f);
        float3 _geometric_normal = float3(0.0f, 0.0f, 1.0f);
        float3 _shading_normal = float3(0.0f, 0.0f, 1.0f);
        float2 _uv = float2(0.0f, 0.0f);
        uint _primitive_index = 0u;
        uint _submesh_index = 0u;
        uint _triangle_index = 0u;
        uint _material_index = 0u;
        bool _front_face = false;
    };

    class AILU_API CpuTraceScene
    {
    public:
        bool Build(const CpuTraceSceneInput &input, String &error);

        bool TraceClosest(const CpuTraceRay &ray, CpuTraceHit &hit) const;
        bool TraceAny(const CpuTraceRay &ray) const;
        bool LoadSurface(const CpuTraceRay &ray, const CpuTraceHit &hit, CpuTraceSurface &surface) const;
        Material EvaluateMaterial(uint material_index, float2 uv, float manual_mip_bias = 0.0f) const;

        std::span<const CpuTraceTriangle> Triangles() const { return {_triangles.data(), _triangles.size()}; }
        std::span<const CpuTraceMaterial> Materials() const { return {_materials.data(), _materials.size()}; }
        std::span<const CpuTraceLight> Lights() const { return {_lights.data(), _lights.size()}; }
        std::span<const CpuTextureSnapshot> Textures() const { return {_textures.data(), _textures.size()}; }
        CpuTraceSceneProfile Profile() const { return _profile; }
        std::span<const BVHNode> BvhNodes() const { return {_bvh_nodes.data(), _bvh_nodes.size()}; }
        std::span<const u32> ReorderedIndices() const { return {_reordered_indices.data(), _reordered_indices.size()}; }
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
        Vector<CpuTextureSnapshot> _textures;
        CpuTraceSceneProfile _profile = CpuTraceSceneProfile::kUntexturedOpaque;
        Vector<BVHNode> _bvh_nodes;
        Vector<u32> _reordered_indices;
        u64 _snapshot_revision = 0u;
        u32 _maximum_bvh_depth = 0u;
        bool _built = false;
    };
}
