#pragma once

#include "Assets/AssetArtifact.h"
#include "Render/Mesh.h"
#include "Render/ShaderInterop.h"

namespace Ailu
{
    inline constexpr u32 kMeshArtifactMetadataSection = 1u;
    inline constexpr u32 kMeshArtifactPositionsSection = 2u;
    inline constexpr u32 kMeshArtifactNormalsSection = 3u;
    inline constexpr u32 kMeshArtifactTangentsSection = 4u;
    inline constexpr u32 kMeshArtifactColorsSection = 5u;
    inline constexpr u32 kMeshArtifactUv0Section = 6u;
    inline constexpr u32 kMeshArtifactUv1Section = 7u;
    inline constexpr u32 kMeshArtifactUv2Section = 8u;
    inline constexpr u32 kMeshArtifactUv3Section = 9u;
    inline constexpr u32 kMeshArtifactSubmeshesSection = 10u;
    inline constexpr u32 kMeshArtifactBoundsSection = 11u;
    inline constexpr u32 kMeshArtifactTriangleBoundsSection = 12u;
    inline constexpr u32 kMeshArtifactTriangleDataSection = 13u;
    inline constexpr u32 kMeshArtifactBvhSection = 14u;
    inline constexpr u32 kMeshArtifactBvhRangesSection = 15u;
    inline constexpr u32 kMeshArtifactBoneIndicesSection = 16u;
    inline constexpr u32 kMeshArtifactBoneWeightsSection = 17u;
    inline constexpr u32 kMeshArtifactMeshBindGlobalSection = 18u;
    inline constexpr u32 kMeshArtifactMaterialsSection = 19u;
    inline constexpr u32 kMeshArtifactMaterialIdentitySection = 20u;

    struct AILU_API MeshArtifact
    {
        String _name;
        HeapVector<Vector3f, EMemoryTag::kResource> _positions;
        HeapVector<Vector3f, EMemoryTag::kResource> _normals;
        HeapVector<Vector4f, EMemoryTag::kResource> _tangents;
        HeapVector<Color, EMemoryTag::kResource> _colors;
        Array<HeapVector<Vector2f, EMemoryTag::kResource>, Render::Mesh::kMaxUVChannels> _uvs;
        HeapVector<Render::Mesh::Submesh, EMemoryTag::kResource> _submeshes;
        HeapVector<AABB, EMemoryTag::kResource> _bounds;
        HeapVector<AABB, EMemoryTag::kResource> _triangle_bounds;
        HeapVector<Render::TriangleData, EMemoryTag::kResource> _triangle_data;
        HeapVector<BVHNode, EMemoryTag::kResource> _bvh_nodes;
        HeapVector<Vector2UInt, EMemoryTag::kResource> _submesh_bvh_ranges;
        u32 _vertex_count = 0u;
        u32 _triangle_count = 0u;
        bool _is_skeleton = false;
        HeapVector<Vector4D<u32>, EMemoryTag::kResource> _bone_indices;
        HeapVector<Vector4f, EMemoryTag::kResource> _bone_weights;
        Matrix4x4f _mesh_bind_global = Matrix4x4f::Identity();
        //按 submesh 顺序保存的导入材质信息，缺了它 artifact 命中后网格会丢掉全部材质
        Vector<Render::Mesh::ImportedMaterialInfo> _materials;
    };

    AILU_API bool BuildMeshArtifact(const Render::Mesh &mesh, MeshArtifact &out_artifact);
    AILU_API u64 HashMeshGeometry(const MeshArtifact &artifact);
    AILU_API u64 HashMeshGeometry(const Render::Mesh &mesh);
    AILU_API bool SerializeMeshArtifact(const MeshArtifact &artifact, const AssetArtifactKey &key, Vector<u8> &out_data);
    AILU_API bool DeserializeMeshArtifact(std::span<const u8> data, const AssetArtifactKey &key,
                                          MeshArtifact &out_artifact);
    AILU_API Ref<Render::Mesh> CreateMeshFromArtifact(const MeshArtifact &artifact);
}
