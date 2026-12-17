#pragma once
#include "Framework/Core/Containers/AllocatorContainers.h"
#include "Framework/Common/CpuPayload.h"
#ifndef __MESH_H__
#define __MESH_H__
#include "Animation/SkeletonAsset.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Geometry.h"
#include "Framework/Core/CoreMinimal.h"
#include "Assets/AssetRef.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Array.h"
#include "Objects/Object.h"
#include <string>
#include <span>
#include <unordered_map>
#include "Framework/Math/BVHNode.h"
#include "generated/Mesh.gen.h"


namespace Ailu
{
    class FbxParser;
    class GltfParser;

    namespace Render
    {
        class VertexBuffer;
        class IndexBuffer;
        enum class EVertexSemantic : u8;
        struct TriangleData;

        ACLASS()
        class AILU_API Mesh : public Object, public ICpuPayloadProvider
        {
            GENERATED_BODY()
            friend class FbxParser;
            friend class GltfParser;

        public:
            inline static constexpr u8 kMaxUVChannels = 4u;
            //-----------------------------------------
            // Nested Types
            //-----------------------------------------
            struct ImportedMaterialInfo
            {
                std::string _name;
                u64 _source_id = 0u;
                String _local_id;
                String _binding_key;
                Vector<u16> _legacy_slots;
                u16 _slot = 0;
                std::array<std::string, 5> _textures;
                Color _diffuse = Color(1.0f);
                Color _specular = Color(1.0f);
                Color _emissive = Color(0.0f);
                f32 _roughness = 1.0f;
                //导入时由生成的 MAT_ 资产回填，供 mesh 资产记录 per-submesh 材质引用
                Guid _asset_guid = Guid::EmptyGuid();

                ImportedMaterialInfo(u16 s = 0, std::string n = "")
                    : _name(std::move(n)), _slot(s) {}
            };

            struct Submesh
            {
                OwnedHeapVector<u32, EMemoryTag::kResource> _indices;
                AABB _bounds{};

                Submesh() = default;
                explicit Submesh(ObjectId owner_id) : _indices(OwnedHeapAllocator<u32, EMemoryTag::kResource>(owner_id)) {}
            };

        public:
            //-----------------------------------------
            // Static Primitive Meshes
            //-----------------------------------------
            inline static std::weak_ptr<Mesh> s_cube;
            inline static std::weak_ptr<Mesh> s_sphere;
            inline static std::weak_ptr<Mesh> s_plane;
            inline static std::weak_ptr<Mesh> s_capsule;
            inline static std::weak_ptr<Mesh> s_cylinder;
            inline static std::weak_ptr<Mesh> s_cone;
            inline static std::weak_ptr<Mesh> s_torus;
            inline static std::weak_ptr<Mesh> s_monkey;
            inline static std::weak_ptr<Mesh> s_quad;
            inline static std::weak_ptr<Mesh> s_fullscreen_triangle;

        public:
            //-----------------------------------------
            // Lifecycle
            //-----------------------------------------
            Mesh();
            explicit Mesh(String name);
            ~Mesh();
            CpuPayloadUsage GetCpuPayloadUsage() const override;
            static Ref<Mesh> CreateFromData(String name, HeapVector<Vector3f, EMemoryTag::kResource> &&vertices,
                                            HeapVector<Vector3f, EMemoryTag::kResource> &&normals,
                                            HeapVector<Vector4f, EMemoryTag::kResource> &&tangents,
                                            HeapVector<Vector2f, EMemoryTag::kResource> &&uvs,
                                            HeapVector<HeapVector<u32, EMemoryTag::kResource>, EMemoryTag::kResource> &&submeshes,
                                            const AABB &bounds, bool build_derived_data = true);
            // Copies little-endian float32 attribute streams and uint32 indices into Mesh-owned storage.
            // Input spans are borrowed only for this call. Invalid lengths or indices return nullptr.
            static Ref<Mesh> CreateFromStreams(String name, std::span<const u8> positions, std::span<const u8> normals,
                                               std::span<const u8> tangents, std::span<const u8> uvs,
                                               std::span<const std::span<const u8>> submesh_indices, const AABB &bounds,
                                               bool build_derived_data = true);
            virtual void Apply();
            // Rebuilds local triangles/BVH. Owners must also publish matching bounds via SetBounds after position/layout changes.
            virtual void BuildDerivedData();
            void BuildDerivedDataCpu();
            void SyncIndexBuffersFromSubmeshes();
            virtual void UploadGpuResources();
            virtual void Clear();

            Mesh(const Mesh &) = delete;
            Mesh &operator=(const Mesh &) = delete;
            Mesh(Mesh &&) = delete;
            Mesh &operator=(Mesh &&) = delete;

        public:
            void SetVertices(std::span<const Vector3f> vertices);
            void SetVertices(HeapVector<Vector3f, EMemoryTag::kResource> &&vertices);
            void SetNormals(std::span<const Vector3f> normals);
            void SetNormals(HeapVector<Vector3f, EMemoryTag::kResource> &&normals);
            void SetTangents(std::span<const Vector4f> tangents);
            void SetTangents(HeapVector<Vector4f, EMemoryTag::kResource> &&tangents);
            void SetColors(std::span<const Color> colors);
            void SetColors(HeapVector<Color, EMemoryTag::kResource> &&colors);
            void SetBounds(std::span<const AABB> bounds);
            void SetDerivedData(HeapVector<AABB, EMemoryTag::kResource> &&triangle_bounds, HeapVector<TriangleData, EMemoryTag::kResource> &&triangle_data,
                                HeapVector<BVHNode, EMemoryTag::kResource> &&bvh_nodes, HeapVector<Vector2UInt, EMemoryTag::kResource> &&bvh_node_ranges,
                                u32 triangle_count);
            void SetUVs(std::span<const Vector2f> uv, u8 channel = 0u);
            void SetUVs(HeapVector<Vector2f, EMemoryTag::kResource> &&uv, u8 channel = 0u);

            void AddSubmesh(std::span<const u32> indices);
            void AddSubmesh(HeapVector<u32, EMemoryTag::kResource> &&indices);
            void SetVerticesCount(u32 count) { _vertex_count = count; }
            void RecalculateTriangleCount() noexcept;
            //-----------------------------------------
            // Accessors
            //-----------------------------------------
            [[nodiscard]] std::span<const Vector3f> GetVertices() const noexcept;
            [[nodiscard]] std::span<const Vector3f> GetNormals() const noexcept;
            [[nodiscard]] std::span<const Vector4f> GetTangents() const noexcept;
            [[nodiscard]] std::span<const Color> GetColors() const noexcept;
            [[nodiscard]] std::span<const Vector2f> GetUVs(uint8_t channel = 0) const noexcept;

            [[nodiscard]] std::span<const u32> GetIndices(u16 submesh_index = 0) const noexcept;
            [[nodiscard]] i32 GetIndicesCount(u16 submesh_index = 0) const noexcept;

            [[nodiscard]] u16 SubmeshCount() const noexcept { return static_cast<u16>(_submeshes.size()); }
            [[nodiscard]] const OwnedHeapVector<AABB, EMemoryTag::kResource> &BoundBox() const noexcept { return _bounds; }
            [[nodiscard]] const AABB &GetBoundBox(u16 index = 0) const noexcept { return _bounds.at(index); }

            [[nodiscard]] const Ref<VertexBuffer> &GetVertexBuffer() const noexcept { return _vertex_buffer; }
            [[nodiscard]] const Ref<IndexBuffer> &GetIndexBuffer(u16 submesh_index = 0) const noexcept;
            [[nodiscard]] i32 GetNormalStream() const noexcept { return _normal_stream; }
            [[nodiscard]] i32 GetTangentStream() const noexcept { return _tangent_stream; }
            [[nodiscard]] i32 GetBindlessVertexStreamIndex(EVertexSemantic semantic) const noexcept;
            [[nodiscard]] i32 GetBindlessVertexStreamIndex(EVertexSemantic semantic,
                                                           const VertexBuffer *vertex_buffer) const noexcept;
            [[nodiscard]] u32 GetTriangleStart(u16 submesh_index) const noexcept;
            [[nodiscard]] u32 GetTriangleCount(u16 submesh_index) const noexcept;
            [[nodiscard]] u32 GetBVHNodeStart(u16 submesh_index) const noexcept;
            [[nodiscard]] u32 GetBVHNodeCount(u16 submesh_index) const noexcept;

            [[nodiscard]] std::span<const AABB> GetTriangleBounds() const noexcept;
            [[nodiscard]] std::span<const TriangleData> GetTriangleData() const noexcept;
            [[nodiscard]] std::span<const BVHNode> GetBVHNodes() const noexcept;

            u32 GetVertexCount() const noexcept { return _vertex_count; }
            u32 GetTriangleCount() const noexcept { return _triangle_count; }
            [[nodiscard]] bool HasDerivedData() const noexcept { return _derived_data_ready; }
            // Owner-thread revision of local tracing data/bounds; independent of asset publication and GPU completion.
            [[nodiscard]] u64 GeometryRevision() const noexcept { return _geometry_revision; }
            //-----------------------------------------
            // Imported Material Cache (Import Stage Only)
            //-----------------------------------------
            void AddCacheMaterial(ImportedMaterialInfo material) { _imported_taterials.emplace_back(std::move(material)); }
            [[nodiscard]] const Vector<ImportedMaterialInfo> &GetCacheMaterials() const noexcept { return _imported_taterials; }
            Vector<ImportedMaterialInfo> &GetMutableCacheMaterials() noexcept { return _imported_taterials; }
            void SetCacheMaterialAssetGuid(u16 slot, const Guid &material_asset)
            {
                if (slot < _imported_taterials.size())
                    _imported_taterials[slot]._asset_guid = material_asset;
            }

        protected:
            ////-----------------------------------------
            //// Internal Helpers
            ////-----------------------------------------
            //void UpdateBounds();
            //void UploadToGPU();
            void GenerateTriangleBounds();
        protected:
            //-----------------------------------------
            // CPU Data
            //-----------------------------------------
            OwnedHeapVector<Vector3f, EMemoryTag::kResource> _vertices;
            OwnedHeapVector<Vector3f, EMemoryTag::kResource> _normals;
            OwnedHeapVector<Vector4f, EMemoryTag::kResource> _tangents;
            OwnedHeapVector<Color, EMemoryTag::kResource> _colors;
            Array<OwnedHeapVector<Vector2f, EMemoryTag::kResource>, kMaxUVChannels> _uvs;// up to 4 UV sets

            OwnedHeapVector<Submesh, EMemoryTag::kResource> _submeshes;
            OwnedHeapVector<AABB, EMemoryTag::kResource> _bounds;// 0 = full mesh, [1..] = per-submesh
            OwnedHeapVector<AABB, EMemoryTag::kResource> _triangle_bounds;// per-triangle bounds
            OwnedHeapVector<TriangleData, EMemoryTag::kResource> _triangle_data;
            OwnedHeapVector<BVHNode, EMemoryTag::kResource> _bvh_nodes;
            OwnedHeapVector<Vector2UInt, EMemoryTag::kResource> _submesh_bvh_node_ranges;
            Vector<ImportedMaterialInfo> _imported_taterials;

            //-----------------------------------------
            // GPU Data
            //-----------------------------------------
            Ref<VertexBuffer> _vertex_buffer;
            OwnedHeapVector<Ref<IndexBuffer>, EMemoryTag::kResource> _index_buffers;
            i32 _normal_stream = -1;
            i32 _tangent_stream = -1;

            //-----------------------------------------
            // Metadata
            //-----------------------------------------
            u32 _vertex_count = 0u;
            u32 _triangle_count = 0u;
            bool _derived_data_ready = false;
            u64 _geometry_revision = 0u;
        };

        AILU_API String GetImportedMaterialLocalId(const Mesh::ImportedMaterialInfo &material);

        ACLASS()
        class AILU_API SkeletonMesh : public Mesh
        {
            GENERATED_BODY()
        public:
            inline static bool s_use_local_transf = false;
            SkeletonMesh();
            explicit SkeletonMesh(const String &name);
            ~SkeletonMesh();
            CpuPayloadUsage GetCpuPayloadUsage() const override;
            void Apply() final;
            void BuildDerivedData() final;
            void Clear() final;
            void SetBoneWeights(std::span<const Vector4f> bone_weights);
            void SetBoneWeights(HeapVector<Vector4f, EMemoryTag::kResource> &&bone_weights);
            void SetBoneIndices(std::span<const Vector4D<u32>> bone_indices);
            void SetBoneIndices(HeapVector<Vector4D<u32>, EMemoryTag::kResource> &&bone_indices);
            bool RemapBoneIndices(std::span<const u16> bone_remap);
            void SetMeshBindGlobalTransform(const Matrix4x4f &transform);
            void RestoreBindPoseVertices();
            void BuildSkinMatrixPalette(std::span<const Matrix4x4f> global_pose_palette,
                                        Vector<Matrix4x4f> &out_palette) const;
            void BuildMeshSpaceJointPositions(std::span<const Matrix4x4f> global_pose_palette,
                                              Vector<Vector3f> &out_positions) const;
            [[nodiscard]] std::span<const Vector4D<u32>> GetBoneIndices() const noexcept;
            [[nodiscard]] std::span<const Vector4f> GetBoneWeights() const noexcept;
            [[nodiscard]] std::span<const Vector3f> GetPreviousVertices() const noexcept;
            [[nodiscard]] const Matrix4x4f &GetMeshBindGlobalTransform() const noexcept { return _mesh_bind_global; };
            [[nodiscard]] const Matrix4x4f &GetMeshCurrentGlobalInverseTransform() const noexcept
            {
                return _mesh_current_global_inv;
            };
            void SetSkeletonAsset(Ref<SkeletonAsset> skeleton_asset) { _skeleton_asset.Clear(); _skeleton_guid = Guid::EmptyGuid(); _runtime_skeleton = std::move(skeleton_asset); }
            void SetSkeletonAsset(const Guid &guid, Ref<SkeletonAsset> skeleton_asset)
            {
                _skeleton_guid = guid;
                _runtime_skeleton.reset();
                _skeleton_asset.Set(guid, std::move(skeleton_asset));
            }
            [[nodiscard]] const AssetRef<SkeletonAsset> &GetSkeletonAsset() const noexcept { return _skeleton_asset; }
            [[nodiscard]] const Guid &SkeletonGuid() const { return _skeleton_guid; }
            [[nodiscard]] Ref<SkeletonAsset> SkeletonSnapshot() const { return !_skeleton_guid.IsEmpty() ? _skeleton_asset.Get() : _runtime_skeleton; }

        private:
            AssetRef<SkeletonAsset> _skeleton_asset;
            Guid _skeleton_guid = Guid::EmptyGuid();
            Ref<SkeletonAsset> _runtime_skeleton;
            OwnedHeapVector<Vector4f, EMemoryTag::kResource> _bone_weights;
            OwnedHeapVector<Vector4D<u32>, EMemoryTag::kResource> _bone_indices;
            OwnedHeapVector<Vector3f, EMemoryTag::kResource> _previous_vertices;
            Matrix4x4f _mesh_bind_global = Matrix4x4f::Identity();
            Matrix4x4f _mesh_current_global_inv = Matrix4x4f::Identity();
        };
    }// namespace Render
}// namespace Ailu::Render


#endif// !__MESH_H__
