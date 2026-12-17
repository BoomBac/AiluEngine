#include "Framework/Math/BVHBuilder.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "pch.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/ShaderInterop.h"
#include "Animation/SkeletonAsset.h"
#include "Render/GraphicsContext.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/TimeMgr.h"
#include <bit>
#include <cstddef>
#include <cstring>
#include <limits>
#include <type_traits>

namespace Ailu::Render
{
    namespace
    {
        template<typename T, EMemoryTag Tag, typename SourceAllocator>
        void MoveRangeToOwned(OwnedHeapVector<T, Tag> &destination, std::vector<T, SourceAllocator> &source)
        {
            // Reserve once and move elements explicitly: the math namespace's generic operator- conflicts with MSVC move_iterator distance.
            destination.reserve(source.size());
            destination.clear();
            for (auto &value : source) destination.emplace_back(std::move(value));
        }

        // Wire streams contain consecutive IEEE float32 components. These assertions establish the exact
        // component representation of the engine vectors. Copy into already constructed objects, never
        // reinterpret the unaligned packet as an array of Vector types. Vector assignment is nontrivial.
        static_assert(std::endian::native == std::endian::little && sizeof(f32) == 4u && std::numeric_limits<f32>::is_iec559);
        static_assert(std::is_standard_layout_v<Vector2f> && std::is_standard_layout_v<Vector3f> && std::is_standard_layout_v<Vector4f>);
        static_assert(sizeof(Vector2f) == 2u * sizeof(f32) && offsetof(Vector2f, x) == 0u && offsetof(Vector2f, y) == sizeof(f32));
        static_assert(sizeof(Vector3f) == 3u * sizeof(f32) && offsetof(Vector3f, x) == 0u && offsetof(Vector3f, y) == sizeof(f32)
                      && offsetof(Vector3f, z) == 2u * sizeof(f32));
        static_assert(sizeof(Vector4f) == 4u * sizeof(f32) && offsetof(Vector4f, x) == 0u && offsetof(Vector4f, y) == sizeof(f32)
                      && offsetof(Vector4f, z) == 2u * sizeof(f32) && offsetof(Vector4f, w) == 3u * sizeof(f32));
        static_assert(sizeof(u32) == 4u && std::is_trivially_copyable_v<u32>);

        template<typename T>
        void CopyFloatStream(OwnedHeapVector<T, EMemoryTag::kResource> &destination, std::span<const u8> source)
        {
            destination.resize(source.size() / sizeof(T));
            if (!source.empty())
                std::memcpy(static_cast<void *>(destination.data()), source.data(), source.size());
        }
    }

    std::span<const Vector3f> Mesh::GetVertices() const noexcept
    {
        return _vertices;
    }

    std::span<const Vector3f> Mesh::GetNormals() const noexcept
    {
        return _normals;
    }

    std::span<const Vector4f> Mesh::GetTangents() const noexcept
    {
        return _tangents;
    }

    std::span<const Color> Mesh::GetColors() const noexcept
    {
        return _colors;
    }

    std::span<const Vector2f> Mesh::GetUVs(uint8_t channel) const noexcept
    {
        return _uvs.at(channel);
    }

    std::span<const AABB> Mesh::GetTriangleBounds() const noexcept
    {
        return _triangle_bounds;
    }

    std::span<const BVHNode> Mesh::GetBVHNodes() const noexcept
    {
        return _bvh_nodes;
    }

    std::span<const Vector4D<u32>> SkeletonMesh::GetBoneIndices() const noexcept
    {
        return _bone_indices;
    }

    std::span<const Vector4f> SkeletonMesh::GetBoneWeights() const noexcept
    {
        return _bone_weights;
    }

    std::span<const Vector3f> SkeletonMesh::GetPreviousVertices() const noexcept
    {
        return _previous_vertices;
    }

    CpuPayloadUsage Mesh::GetCpuPayloadUsage() const
    {
        auto usage = CpuPayloadUsage::Known(
            "Owned geometry and derived arrays plus imported material strings/metadata and reference slots. "
            "Material standard strings/vectors are Payload-only and not Owner allocator tracked; excludes "
            "Object/control-block, allocator/node overhead, references and GPU backing. Payload is independent from allocator accounting.");
        usage.AddString(_name);
        usage.AddVector(_vertices);
        usage.AddVector(_normals);
        usage.AddVector(_tangents);
        usage.AddVector(_colors);
        for (const auto &uv : _uvs) usage.AddVector(uv);
        usage.AddVector(_submeshes);
        for (const auto &submesh : _submeshes) usage.AddVector(submesh._indices);
        usage.AddVector(_bounds);
        usage.AddVector(_triangle_bounds);
        usage.AddVector(_triangle_data);
        usage.AddVector(_bvh_nodes);
        usage.AddVector(_submesh_bvh_node_ranges);
        usage.AddVector(_imported_taterials);
        for (const auto &material : _imported_taterials)
        {
            usage.AddString(material._name);
            usage.AddString(material._local_id);
            usage.AddString(material._binding_key);
            usage.AddVector(material._legacy_slots);
            for (const auto &texture : material._textures) usage.AddString(texture);
        }
        usage.AddVector(_index_buffers);
        return usage;
    }

    CpuPayloadUsage SkeletonMesh::GetCpuPayloadUsage() const
    {
        auto usage = Mesh::GetCpuPayloadUsage();
        if (!usage._available) return usage;
        usage._coverage_note =
            "Mesh payload plus owned bone weights/indices and retained previous vertices. "
            "Imported material standard strings/vectors are Payload-only and not Owner allocator tracked; excludes "
            "Object/control-block, allocator/node overhead, references, referenced SkeletonAsset and GPU backing. "
            "Payload is independent from allocator accounting.";
        usage.AddVector(_bone_weights);
        usage.AddVector(_bone_indices);
        usage.AddVector(_previous_vertices);
        return usage;
    }

    String GetImportedMaterialLocalId(const Mesh::ImportedMaterialInfo &material)
    {
        if (!material._local_id.empty())
            return material._local_id;
        if (material._source_id != 0u)
            return std::format("source:{}", material._source_id);
        return std::format("value:{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}",
            material._name, material._textures[0], material._textures[1], material._textures[2],
            material._textures[3], material._textures[4], material._diffuse.r, material._diffuse.g,
            material._diffuse.b, material._diffuse.a, material._specular.r, material._specular.g,
            material._specular.b, material._specular.a, material._emissive.r, material._emissive.g,
            material._emissive.b, material._emissive.a, material._roughness);
    }

#pragma region Mesh
	std::span<const TriangleData> Mesh::GetTriangleData() const noexcept
	{
		return _triangle_data;
	}

	Mesh::Mesh()
		: _vertices(OwnedHeapAllocator<Vector3f, EMemoryTag::kResource>(ID())),
		  _normals(OwnedHeapAllocator<Vector3f, EMemoryTag::kResource>(ID())),
		  _tangents(OwnedHeapAllocator<Vector4f, EMemoryTag::kResource>(ID())),
		  _colors(OwnedHeapAllocator<Color, EMemoryTag::kResource>(ID())),
		  _uvs{OwnedHeapVector<Vector2f, EMemoryTag::kResource>(OwnedHeapAllocator<Vector2f, EMemoryTag::kResource>(ID())),
		       OwnedHeapVector<Vector2f, EMemoryTag::kResource>(OwnedHeapAllocator<Vector2f, EMemoryTag::kResource>(ID())),
		       OwnedHeapVector<Vector2f, EMemoryTag::kResource>(OwnedHeapAllocator<Vector2f, EMemoryTag::kResource>(ID())),
		       OwnedHeapVector<Vector2f, EMemoryTag::kResource>(OwnedHeapAllocator<Vector2f, EMemoryTag::kResource>(ID()))},
		  _submeshes(OwnedHeapAllocator<Submesh, EMemoryTag::kResource>(ID())),
		  _bounds(OwnedHeapAllocator<AABB, EMemoryTag::kResource>(ID())),
		  _triangle_bounds(OwnedHeapAllocator<AABB, EMemoryTag::kResource>(ID())),
		  _triangle_data(OwnedHeapAllocator<TriangleData, EMemoryTag::kResource>(ID())),
		  _bvh_nodes(OwnedHeapAllocator<BVHNode, EMemoryTag::kResource>(ID())),
		  _submesh_bvh_node_ranges(OwnedHeapAllocator<Vector2UInt, EMemoryTag::kResource>(ID())),
		  _index_buffers(OwnedHeapAllocator<Ref<IndexBuffer>, EMemoryTag::kResource>(ID()))
	{
		_vertex_count = 0u;
	}

	Mesh::Mesh(String name) : Mesh()
	{
		_name = name;
	}
	Ref<Mesh> Mesh::CreateFromData(String name, HeapVector<Vector3f, EMemoryTag::kResource> &&vertices,
        HeapVector<Vector3f, EMemoryTag::kResource> &&normals, HeapVector<Vector4f, EMemoryTag::kResource> &&tangents,
        HeapVector<Vector2f, EMemoryTag::kResource> &&uvs,
        HeapVector<HeapVector<u32, EMemoryTag::kResource>, EMemoryTag::kResource> &&submeshes,
        const AABB &bounds, bool build_derived_data)
	{
	    CpuDiagnosticScope diagnostic_scope("mesh.create_from_data");
	    PROFILE_BLOCK_CPU("mesh.create_from_data");
		auto mesh = MakeRef<Mesh>(std::move(name));
		mesh->SetVertices(std::move(vertices));
		mesh->SetNormals(std::move(normals));
		mesh->SetTangents(std::move(tangents));
		mesh->SetUVs(std::move(uvs));

		Vector<AABB> mesh_bounds;
		mesh_bounds.reserve(submeshes.size() + 1u);
		mesh_bounds.push_back(bounds);
		u32 triangle_count = 0u;
		for (auto &indices : submeshes)
		{
			AABB submesh_bounds = AABB::Infinity();
			for (u32 vertex_index : indices)
				AABB::Encapsulate(submesh_bounds, mesh->GetVertices()[vertex_index]);
			mesh_bounds.push_back(indices.empty() ? bounds : submesh_bounds);
			triangle_count += static_cast<u32>(indices.size() / 3u);
			mesh->AddSubmesh(std::move(indices));
		}
		mesh->SetBounds(std::span<const AABB>(mesh_bounds.data(), mesh_bounds.size()));
		if (build_derived_data)
		{
			mesh->BuildDerivedData();
			mesh->UploadGpuResources();
		}
		else
		{
			// Synthetic raster-only meshes intentionally do not build CPU triangle/BVH data.
			mesh->_triangle_count = triangle_count;
			mesh->UploadGpuResources();
		}
		return mesh;
	}
    Ref<Mesh> Mesh::CreateFromStreams(String name, std::span<const u8> positions, std::span<const u8> normals,
                                      std::span<const u8> tangents, std::span<const u8> uvs,
                                      std::span<const std::span<const u8>> submesh_indices, const AABB &bounds,
                                      bool build_derived_data)
    {
        CpuDiagnosticScope diagnostic_scope("mesh.create_from_streams");
        if (positions.empty() || positions.size() % sizeof(Vector3f) != 0u || tangents.size() > std::numeric_limits<u32>::max() || submesh_indices.empty()
            || submesh_indices.size() > std::numeric_limits<u16>::max())
            return {};
        const size_t vertex_count = positions.size() / sizeof(Vector3f);
        if (vertex_count > std::numeric_limits<u32>::max() || normals.size() / sizeof(Vector3f) != vertex_count
            || normals.size() % sizeof(Vector3f) != 0u || tangents.size() / sizeof(Vector4f) != vertex_count
            || tangents.size() % sizeof(Vector4f) != 0u || uvs.size() / sizeof(Vector2f) != vertex_count
            || uvs.size() % sizeof(Vector2f) != 0u)
            return {};
        u64 triangle_count = 0u;
        for (const auto indices : submesh_indices)
        {
            if (indices.size() % (3u * sizeof(u32)) != 0u || indices.size() > std::numeric_limits<u32>::max())
                return {};
            triangle_count += indices.size() / (3u * sizeof(u32));
            if (triangle_count > std::numeric_limits<u32>::max())
                return {};
        }

        auto mesh = MakeRef<Mesh>(std::move(name));
        CopyFloatStream(mesh->_vertices, positions);
        CopyFloatStream(mesh->_normals, normals);
        CopyFloatStream(mesh->_tangents, tangents);
        CopyFloatStream(mesh->_uvs[0], uvs);
        mesh->_vertex_count = static_cast<u32>(vertex_count);
        mesh->_submeshes.reserve(submesh_indices.size());
        Vector<AABB> mesh_bounds;
        mesh_bounds.reserve(submesh_indices.size() + 1u);
        mesh_bounds.push_back(bounds);
        for (const auto source : submesh_indices)
        {
            mesh->_submeshes.emplace_back(mesh->ID());
            auto &indices = mesh->_submeshes.back()._indices;
            indices.resize(source.size() / sizeof(u32));
            if (!source.empty())
                std::memcpy(indices.data(), source.data(), source.size());

            // Index validation is required before dereferencing positions. Fuse it with the existing
            // per-submesh bounds pass so malformed input cannot reach BVH construction or GPU upload.
            AABB submesh_bounds = AABB::Infinity();
            for (const u32 index : indices)
            {
                if (index >= vertex_count)
                    return {};
                AABB::Encapsulate(submesh_bounds, mesh->_vertices[index]);
            }
            mesh_bounds.push_back(indices.empty() ? bounds : submesh_bounds);
        }
        mesh->SetBounds(std::span<const AABB>(mesh_bounds.data(), mesh_bounds.size()));
        if (build_derived_data)
        {
            mesh->BuildDerivedData();
            mesh->UploadGpuResources();
        }
        else
        {
            mesh->_triangle_count = static_cast<u32>(triangle_count);
            mesh->UploadGpuResources();
        }
        return mesh;
    }

	Mesh::~Mesh()
	{
		Clear();
	}
	void Mesh::Clear()
	{
		_vertices.clear();
		_normals.clear();
		_colors.clear();
		_tangents.clear();
		for (auto &uv: _uvs)
			uv.clear();
		_submeshes.clear();
		_bounds.clear();
		_triangle_bounds.clear();
		_triangle_data.clear();
		_bvh_nodes.clear();
		_submesh_bvh_node_ranges.clear();
		_imported_taterials.clear();
		_vertex_count = 0;
		_triangle_count = 0u;
		_derived_data_ready = false;
		++_geometry_revision;
		_normal_stream = -1;
		_tangent_stream = -1;
		//TODO:release gpu data...
	}
	void Mesh::SetVertices(std::span<const Vector3f> vertices)
	{
		_vertex_count = static_cast<u32>(vertices.size());
		_vertices.assign(vertices.begin(), vertices.end());
		_derived_data_ready = false;
		++_geometry_revision;
	}
	void Mesh::SetVertices(HeapVector<Vector3f, EMemoryTag::kResource> &&vertices)
	{
		_vertex_count = static_cast<u32>(vertices.size());
		MoveRangeToOwned(_vertices, vertices);
		_derived_data_ready = false;
		++_geometry_revision;
	}
	void Mesh::SetNormals(std::span<const Vector3f> normals)
	{
		_normals.assign(normals.begin(), normals.end());
		_derived_data_ready = false;
		++_geometry_revision;
	}
	void Mesh::SetNormals(HeapVector<Vector3f, EMemoryTag::kResource> &&normals)
	{
		MoveRangeToOwned(_normals, normals);
		_derived_data_ready = false;
		++_geometry_revision;
	}
	void Mesh::SetTangents(std::span<const Vector4f> tangents)
	{
		_tangents.assign(tangents.begin(), tangents.end());
	}
	void Mesh::SetTangents(HeapVector<Vector4f, EMemoryTag::kResource> &&tangents)
	{
		MoveRangeToOwned(_tangents, tangents);
	}
	void Mesh::SetColors(std::span<const Color> colors)
	{
		_colors.assign(colors.begin(), colors.end());
	}
	void Mesh::SetColors(HeapVector<Color, EMemoryTag::kResource> &&colors)
	{
		MoveRangeToOwned(_colors, colors);
	}
	void Mesh::SetBounds(std::span<const AABB> bounds)
	{
		_bounds.assign(bounds.begin(), bounds.end());
		++_geometry_revision;
	}
	void Mesh::SetDerivedData(HeapVector<AABB, EMemoryTag::kResource> &&triangle_bounds, HeapVector<TriangleData, EMemoryTag::kResource> &&triangle_data,
		HeapVector<BVHNode, EMemoryTag::kResource> &&bvh_nodes, HeapVector<Vector2UInt, EMemoryTag::kResource> &&bvh_node_ranges, u32 triangle_count)
	{
		MoveRangeToOwned(_triangle_bounds, triangle_bounds);
		MoveRangeToOwned(_triangle_data, triangle_data);
		MoveRangeToOwned(_bvh_nodes, bvh_nodes);
		MoveRangeToOwned(_submesh_bvh_node_ranges, bvh_node_ranges);
		_triangle_count = triangle_count;
		_derived_data_ready = true;
		++_geometry_revision;
	}
	void Mesh::AddSubmesh(std::span<const u32> indices)
	{
		OwnedHeapVector<u32, EMemoryTag::kResource> index_data{OwnedHeapAllocator<u32, EMemoryTag::kResource>(ID())};
		index_data.assign(indices.begin(), indices.end());
		_submeshes.emplace_back(ID());
		_submeshes.back()._indices = std::move(index_data);
		_triangle_count += static_cast<u32>(indices.size() / 3u);
		_derived_data_ready = false;
		++_geometry_revision;
	}
	void Mesh::AddSubmesh(HeapVector<u32, EMemoryTag::kResource> &&indices)
	{
		Submesh submesh(ID());
		MoveRangeToOwned(submesh._indices, indices);
		_triangle_count += static_cast<u32>(submesh._indices.size() / 3u);
		_submeshes.emplace_back(std::move(submesh));
		_derived_data_ready = false;
		++_geometry_revision;
	}
	void Mesh::RecalculateTriangleCount() noexcept
	{
		u32 total = 0u;
		for (const auto &submesh : _submeshes)
			total += static_cast<u32>(submesh._indices.size() / 3u);
		_triangle_count = total;
	}
	std::span<const u32> Mesh::GetIndices(u16 submesh_index) const noexcept
	{
		if (submesh_index >= (u16)_submeshes.size())
		{
			LOG_ERROR("Mesh::GetIndices: mesh({}) submesh({}) is invalid!", _name, submesh_index);
			return std::span<const u32>();
		}
		return std::span<const u32>(_submeshes[submesh_index]._indices);
	}
	i32 Mesh::GetIndicesCount(u16 submesh_index) const noexcept
	{
		if (submesh_index >= (u16)_submeshes.size())
		{
			LOG_ERROR("Mesh::GetIndicesCount: mesh({}) submesh({}) is invalid!", _name, submesh_index);
			return -1;
		}
		return (i32)_submeshes[submesh_index]._indices.size();
	}
	const Ref<IndexBuffer> &Mesh::GetIndexBuffer(u16 submesh_index) const noexcept
	{
		if (submesh_index >= (u16) _index_buffers.size())
		{
			LOG_ERROR("Mesh::GetIndicesCount: mesh({}) submesh({}) is invalid!", _name, submesh_index);
			return _index_buffers[0];
		}
		return _index_buffers[submesh_index];
	}
        i32 Mesh::GetBindlessVertexStreamIndex(EVertexSemantic semantic) const noexcept
        {
                return GetBindlessVertexStreamIndex(semantic, _vertex_buffer.get());
        }
        i32 Mesh::GetBindlessVertexStreamIndex(EVertexSemantic semantic,
                const VertexBuffer *vertex_buffer) const noexcept
        {
                if (_vertex_buffer == nullptr || vertex_buffer == nullptr)
                        return -1;

                for (const auto &desc : _vertex_buffer->GetLayout().GetBufferDesc())
                {
                        if (desc._semantic == semantic)
                        {
                                if (auto *gpu_stream = vertex_buffer->GetGpuStream(desc.Stream); gpu_stream != nullptr)
                                        return gpu_stream->GetBindlessSRVIndex();
                                return vertex_buffer->GetBindlessSRVIndex(desc.Stream);
                        }
                }
                return -1;
        }
	u32 Mesh::GetTriangleStart(u16 submesh_index) const noexcept
	{
		if (submesh_index >= (u16)_submeshes.size())
			return 0u;

		u32 triangle_start = 0u;
		for (u16 index = 0u; index < submesh_index; ++index)
			triangle_start += static_cast<u32>(_submeshes[index]._indices.size() / 3u);
		return triangle_start;
	}
	u32 Mesh::GetTriangleCount(u16 submesh_index) const noexcept
	{
		if (submesh_index >= (u16)_submeshes.size())
			return 0u;
		return static_cast<u32>(_submeshes[submesh_index]._indices.size() / 3u);
	}
	u32 Mesh::GetBVHNodeStart(u16 submesh_index) const noexcept
	{
		if (submesh_index >= (u16)_submesh_bvh_node_ranges.size())
			return 0u;
		return _submesh_bvh_node_ranges[submesh_index].x;
	}
	u32 Mesh::GetBVHNodeCount(u16 submesh_index) const noexcept
	{
		if (submesh_index >= (u16)_submesh_bvh_node_ranges.size())
			return 0u;
		return _submesh_bvh_node_ranges[submesh_index].y;
	}

	static void CalculateTriangleBounds(u64 start_triangle_index, u64 end_triangle_index, std::span<const Vector3f> vertices,
		std::span<const u32> indices, Vector<AABB> &triangle_bounds)
	{
		for (u64 i = start_triangle_index; i < end_triangle_index; i++)
		{
			const u32 index0 = indices[i * 3u + 0u];
			const u32 index1 = indices[i * 3u + 1u];
			const u32 index2 = indices[i * 3u + 2u];
			AABB aabb = AABB::Infinity();
			AABB::Encapsulate(aabb, vertices[index0]);
			AABB::Encapsulate(aabb, vertices[index1]);
			AABB::Encapsulate(aabb, vertices[index2]);
			triangle_bounds[i] = aabb;
		}
	}

	void Mesh::GenerateTriangleBounds()
	{
		_triangle_count = 0u;
		_triangle_data.clear();
		_triangle_bounds.clear();
		_bvh_nodes.clear();
		_submesh_bvh_node_ranges.clear();
		_submesh_bvh_node_ranges.resize(_submeshes.size(), Vector2UInt::kZero);
		if (_vertices.empty())
		{
			_derived_data_ready = true;
			return;
		}
		for (const auto &submesh : _submeshes)
			_triangle_count += static_cast<u32>(submesh._indices.size() / 3u);
		_triangle_data.reserve(_triangle_count);
		_triangle_bounds.reserve(_triangle_count);
		{
			const auto vertices = GetVertices();
			const auto normals = GetNormals();
			const auto uv0 = GetUVs(0);
			const bool has_normals = !normals.empty();
			const bool has_uv0 = !uv0.empty();
			if (_submeshes.size() == 1u)
			{
				const u32 single_tris = static_cast<u32>(_submeshes[0]._indices.size() / 3u);
				if (single_tris > 0u)
					_bvh_nodes.reserve(static_cast<size_t>(single_tris) * 2u + 1u);
			}
			for (u16 submesh_index = 0u; submesh_index < static_cast<u16>(_submeshes.size()); ++submesh_index)
			{
				auto &submesh = _submeshes[submesh_index];
				const u32 triangle_count = static_cast<u32>(submesh._indices.size() / 3u);
				if (triangle_count == 0u)
					continue;

				Vector<AABB> local_triangle_bounds(triangle_count);
				CalculateTriangleBounds(0, triangle_count, vertices,
                    std::span<const u32>(submesh._indices.data(), submesh._indices.size()), local_triangle_bounds);

				BVHBuilder builder(local_triangle_bounds);
				auto result = builder.Build();

				HeapVector<u32, EMemoryTag::kResource> reordered_indices(submesh._indices.size());
				for (u32 new_idx = 0u; new_idx < result._reordered_indices.size(); ++new_idx)
				{
					const u32 old_idx = result._reordered_indices[new_idx];
					_triangle_bounds.push_back(local_triangle_bounds[old_idx]);

					const u32 old_base = old_idx * 3u;
					const u32 new_base = new_idx * 3u;
					const u32 index0 = submesh._indices[old_base + 0u];
					const u32 index1 = submesh._indices[old_base + 1u];
					const u32 index2 = submesh._indices[old_base + 2u];
					reordered_indices[new_base + 0u] = index0;
					reordered_indices[new_base + 1u] = index1;
					reordered_indices[new_base + 2u] = index2;

					TriangleData tri{};
					tri.v0 = vertices[index0];
					tri.v1 = vertices[index1];
					tri.v2 = vertices[index2];
					if (has_normals)
					{
						tri.n0 = normals[index0];
						tri.n1 = normals[index1];
						tri.n2 = normals[index2];
					}
					if (has_uv0)
					{
						tri.uv0 = uv0[index0];
						tri.uv1 = uv0[index1];
						tri.uv2 = uv0[index2];
					}
					_triangle_data.push_back(tri);
				}
				MoveRangeToOwned(submesh._indices, reordered_indices);

				_submesh_bvh_node_ranges[submesh_index] = Vector2UInt{ static_cast<u32>(_bvh_nodes.size()), static_cast<u32>(result._nodes.size()) };
				if (_submeshes.size() == 1u)
					MoveRangeToOwned(_bvh_nodes, result._nodes);
				else
					_bvh_nodes.insert(_bvh_nodes.end(), result._nodes.begin(), result._nodes.end());
			}
		}
		_derived_data_ready = true;
	}
	void Mesh::SetUVs(std::span<const Vector2f> uv, u8 channel)
	{
		if (channel >= kMaxUVChannels)
		{
			LOG_ERROR("Mesh::SetUVs: mesh({}) channel({}) is invalid!", _name, channel);
			return;
		}
		if (channel > 1)
		{
			LOG_WARNING("Mesh::SetUVs: mesh({}) only support one uv channel", _name);
			return;
		}
		_uvs[channel].assign(uv.begin(), uv.end());
		if (channel == 0u)
		{
			_derived_data_ready = false;
			++_geometry_revision;
		}
	}
	void Mesh::SetUVs(HeapVector<Vector2f, EMemoryTag::kResource> &&uv, u8 channel)
	{
		if (channel >= kMaxUVChannels)
		{
			LOG_ERROR("Mesh::SetUVs: mesh({}) channel({}) is invalid!", _name, channel);
			return;
		}
		if (channel > 1)
		{
			LOG_WARNING("Mesh::SetUVs: mesh({}) only support one uv channel", _name);
			return;
		}
		MoveRangeToOwned(_uvs[channel], uv);
		if (channel == 0u)
		{
			_derived_data_ready = false;
			++_geometry_revision;
		}
	}
	void Mesh::BuildDerivedDataCpu()
	{
	    CpuDiagnosticScope diagnostic_scope("mesh.build_derived_data");
	    PROFILE_BLOCK_CPU("mesh.build_derived_data");
		_derived_data_ready = false;
		GenerateTriangleBounds();
		++_geometry_revision;
		CpuDiagnosticCollector::Count("mesh.derived_triangles", _triangle_count);
		CpuDiagnosticCollector::Count("mesh.derived_vertices", _vertices.size());
	}

	void Mesh::SyncIndexBuffersFromSubmeshes()
	{
		for (size_t i = 0u; i < _submeshes.size() && i < _index_buffers.size(); ++i)
		{
			if (_index_buffers[i] != nullptr && !_submeshes[i]._indices.empty())
			{
				_index_buffers[i]->SetData(reinterpret_cast<const u8 *>(_submeshes[i]._indices.data()),
				                           static_cast<u32>(_submeshes[i]._indices.size() * sizeof(u32)));
			}
		}
	}

	void Mesh::BuildDerivedData()
	{
		BuildDerivedDataCpu();
		SyncIndexBuffersFromSubmeshes();
	}

	void Mesh::Apply()
	{
		RecalculateTriangleCount();
		UploadGpuResources();
	}

	void Mesh::UploadGpuResources()
	{
	    CpuDiagnosticScope diagnostic_scope("mesh.upload_gpu_resources");
	    PROFILE_BLOCK_CPU("mesh.upload_gpu_resources");
		u8 count = 0;
		Vector<VertexBufferLayoutDesc> desc_list;
		u8 vert_index, normal_index, uv_index, tangent_index;
		_normal_stream = -1;
		_tangent_stream = -1;
                        if (_vertices.size())
		{
			desc_list.push_back({ EVertexSemantic::kPosition, EShaderDateType::kFloat3, count });
			vert_index = count++;
		}
		if (_normals.size())
		{
			desc_list.push_back({ EVertexSemantic::kNormal, EShaderDateType::kFloat3, count });
			normal_index = count++;
			_normal_stream = normal_index;
		}
		if (_uvs[0].size())
		{
			desc_list.push_back({ EVertexSemantic::kTexcoord0, EShaderDateType::kFloat2, count });
			uv_index = count++;
		}
		if (_tangents.size())
		{
			desc_list.push_back({ EVertexSemantic::kTangent, EShaderDateType::kFloat4, count });
			tangent_index = count++;
			_tangent_stream = tangent_index;
		}
		if (!desc_list.empty())
		{
			_vertex_buffer = VertexBuffer::Create(desc_list, _name);
			if (!_vertex_buffer->SetAllocationOwnerId(ID()))
				LOG_ERROR("Mesh {} could not assign its VertexBuffer allocation owner before creation", ID());
			if (_vertices.size()) 
				_vertex_buffer->SetStream(reinterpret_cast<u8 *>(_vertices.data()), _vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat3), vert_index, false);
			if (_normals.size()) 
				_vertex_buffer->SetStream(reinterpret_cast<u8 *>(_normals.data()), _vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat3), normal_index, false);
			if (_uvs[0].size()) 
				_vertex_buffer->SetStream(reinterpret_cast<u8 *>(_uvs[0].data()), _vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat2), uv_index, false);
			if (_tangents.size()) 
				_vertex_buffer->SetStream(reinterpret_cast<u8 *>(_tangents.data()), _vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat4), tangent_index, false);
			_vertex_buffer->Name(_name);
			GraphicsContext::Get().CreateResource(_vertex_buffer.get());
		}
		_index_buffers.resize(_submeshes.size());
		for (int i = 0; i < _submeshes.size(); i++)
		{
			auto &submesh = _submeshes[i];
			if (submesh._indices.size())
			{
				_index_buffers[i] = IndexBuffer::Create(submesh._indices.data(), (u32)submesh._indices.size());
				if (!_index_buffers[i]->SetAllocationOwnerId(ID()))
					LOG_ERROR("Mesh {} could not assign its IndexBuffer allocation owner before creation", ID());
				String ib_name = std::format("{}_{}", _name, i);
				_index_buffers[i]->Name(ib_name);
				GraphicsContext::Get().CreateResource(_index_buffers[i].get());
			}
		}
	}
#pragma endregion

#pragma region SkeletonMesh
	//----------------------------------------------------------------------SkinedMesh---------------------------------------------------------------------------
	SkeletonMesh::SkeletonMesh()
		: Mesh(),
		  _bone_weights(OwnedHeapAllocator<Vector4f, EMemoryTag::kResource>(ID())),
		  _bone_indices(OwnedHeapAllocator<Vector4D<u32>, EMemoryTag::kResource>(ID())),
		  _previous_vertices(OwnedHeapAllocator<Vector3f, EMemoryTag::kResource>(ID()))
	{

	}

	SkeletonMesh::SkeletonMesh(const String& name) : SkeletonMesh()
	{
		_name = name;
	}
	SkeletonMesh::~SkeletonMesh()
	{
		Clear();
	}

	void SkeletonMesh::Clear()
	{
		Mesh::Clear();
		_bone_weights.clear();
		_bone_indices.clear();
		_previous_vertices.clear();
        _skeleton_asset.Clear();
        _runtime_skeleton.reset();
        _skeleton_guid = Guid::EmptyGuid();
	}

	void SkeletonMesh::SetBoneWeights(std::span<const Vector4f> bone_weights)
	{
		_bone_weights.assign(bone_weights.begin(), bone_weights.end());
	}

	void SkeletonMesh::SetBoneWeights(HeapVector<Vector4f, EMemoryTag::kResource> &&bone_weights)
	{
		MoveRangeToOwned(_bone_weights, bone_weights);
	}

	void SkeletonMesh::SetBoneIndices(std::span<const Vector4D<u32>> bone_indices)
	{
		_bone_indices.assign(bone_indices.begin(), bone_indices.end());
	}

	void SkeletonMesh::SetBoneIndices(HeapVector<Vector4D<u32>, EMemoryTag::kResource> &&bone_indices)
	{
		MoveRangeToOwned(_bone_indices, bone_indices);
	}

	bool SkeletonMesh::RemapBoneIndices(std::span<const u16> bone_remap)
	{
		for (auto &indices : _bone_indices)
		{
			for (u32 influence = 0u; influence < 4u; ++influence)
			{
				const u32 source_index = indices[influence];
				if (source_index >= bone_remap.size() || bone_remap[source_index] == Joint::kInvalidJointIndex)
					return false;
				indices[influence] = bone_remap[source_index];
			}
		}
		return true;
	}

	void SkeletonMesh::SetMeshBindGlobalTransform(const Matrix4x4f &transform)
	{
		_mesh_bind_global = transform;
		_mesh_current_global_inv = Math::MatrixInverse(transform);
	}

	void SkeletonMesh::RestoreBindPoseVertices()
	{
		if (_vertex_buffer == nullptr || _vertices.empty())
			return;
		_vertex_buffer->SetData(reinterpret_cast<const u8 *>(_vertices.data()), static_cast<u32>(_vertices.size() * sizeof(Vector3f)), 0u, 0u);
	}

	void SkeletonMesh::BuildSkinMatrixPalette(std::span<const Matrix4x4f> global_pose_palette,
	                                             Vector<Matrix4x4f> &out_palette) const
	{
		out_palette.clear();
		const auto skeleton_asset = SkeletonSnapshot();
		if (!skeleton_asset)
			return;
		const Skeleton &skeleton = skeleton_asset->GetSkeleton();
		if (global_pose_palette.size() != skeleton.JointNum())
			return;
		out_palette.resize(skeleton.JointNum());
		for (const Joint &joint : skeleton)
		{
			out_palette[joint._self] = _mesh_bind_global * joint._inv_bind_pos *
				global_pose_palette[joint._self] * _mesh_current_global_inv;
		}
	}

	void SkeletonMesh::BuildMeshSpaceJointPositions(std::span<const Matrix4x4f> global_pose_palette,
	                                                 Vector<Vector3f> &out_positions) const
	{
		out_positions.clear();
		const auto skeleton_asset = SkeletonSnapshot();
		if (!skeleton_asset)
			return;
		const Skeleton &skeleton = skeleton_asset->GetSkeleton();
		if (global_pose_palette.size() != skeleton.JointNum())
			return;
		out_positions.resize(skeleton.JointNum());
		for (const Joint &joint : skeleton)
			out_positions[joint._self] = TransformCoord(_mesh_current_global_inv,
				TransformCoord(global_pose_palette[joint._self], Vector3f::kZero));
	}

	void SkeletonMesh::BuildDerivedData()
	{
		// Skinned meshes are not included in Scene software BLAS; skip CPU BVH construction.
		RecalculateTriangleCount();
	}

	void SkeletonMesh::Apply()
	{
		u8 count = 0;
		Vector<VertexBufferLayoutDesc> desc_list;
		u8 vert_index = 0u, normal_index = 0u, uv_index = 0u, tangent_index = 0u, prev_vert_index = 0u;
		u8 bone_index_index = 0u, bone_weight_index = 0u;
		_normal_stream = -1;
		_tangent_stream = -1;
		if (_vertices.size())
		{
			desc_list.push_back({ EVertexSemantic::kPosition, EShaderDateType::kFloat3, count });
			vert_index = count++;
		}
		if (_normals.size())
		{
			desc_list.push_back({ EVertexSemantic::kNormal, EShaderDateType::kFloat3, count });
			normal_index = count++;
			_normal_stream = normal_index;
		}
		if (_uvs[0].size())
		{
			desc_list.push_back({ EVertexSemantic::kTexcoord0, EShaderDateType::kFloat2, count });
			uv_index = count++;
		}
		if (_tangents.size())
		{
			desc_list.push_back({ EVertexSemantic::kTangent, EShaderDateType::kFloat4, count });
			tangent_index = count++;
			_tangent_stream = tangent_index;
		}
		if (!_bone_indices.empty())
		{
			desc_list.push_back({ EVertexSemantic::kBoneIndex, EShaderDateType::kuInt4, count });
			bone_index_index = count++;
		}
		if (!_bone_weights.empty())
		{
			desc_list.push_back({ EVertexSemantic::kBoneWeight, EShaderDateType::kFloat4, count });
			bone_weight_index = count++;
		}
		{
			desc_list.push_back({ EVertexSemantic::kTexcoord1, EShaderDateType::kFloat3, count });
			prev_vert_index = count++;
		}
		_vertex_buffer = VertexBuffer::Create(desc_list, _name);
		if (!_vertex_buffer->SetAllocationOwnerId(ID()))
			LOG_ERROR("SkeletonMesh {} could not assign its VertexBuffer allocation owner before creation", ID());
		if (_vertices.size()) 
		{
			_vertex_buffer->SetStream(reinterpret_cast<u8 *>(_vertices.data()), _vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat3), vert_index, true);
			_previous_vertices.assign(_vertices.begin(), _vertices.end());
		}
		if (_normals.size()) _vertex_buffer->SetStream(reinterpret_cast<u8 *>(_normals.data()), _vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat3), normal_index, true);
		if (_uvs[0].size()) _vertex_buffer->SetStream(reinterpret_cast<u8 *>(_uvs[0].data()), _vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat2), uv_index, false);
		if (_tangents.size()) _vertex_buffer->SetStream(reinterpret_cast<u8 *>(_tangents.data()), _vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat4), tangent_index, true);
		if (!_bone_indices.empty())
			_vertex_buffer->SetStream(reinterpret_cast<u8 *>(_bone_indices.data()),
				_vertex_count * ShaderDateTypeSize(EShaderDateType::kuInt4), bone_index_index, false);
		if (!_bone_weights.empty())
			_vertex_buffer->SetStream(reinterpret_cast<u8 *>(_bone_weights.data()),
				_vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat4), bone_weight_index, false);
		_vertex_buffer->SetStream(reinterpret_cast<u8 *>(_previous_vertices.data()), _vertex_count * ShaderDateTypeSize(EShaderDateType::kFloat3), prev_vert_index, true);
		GraphicsContext::Get().CreateResource(_vertex_buffer.get());
		_index_buffers.resize(_submeshes.size());
		_triangle_count = 0u;
		for (int i = 0; i < _submeshes.size(); i++)
		{
			auto &submesh = _submeshes[i];
			if (submesh._indices.size())
			{
				_triangle_count += (u32) submesh._indices.size();
			_index_buffers[i] = IndexBuffer::Create(submesh._indices.data(), (u32)submesh._indices.size());
				if (!_index_buffers[i]->SetAllocationOwnerId(ID()))
					LOG_ERROR("SkeletonMesh {} could not assign its IndexBuffer allocation owner before creation", ID());
				_index_buffers[i]->Name(std::format("{}_{}", _name, i));
				GraphicsContext::Get().CreateResource(_index_buffers[i].get());
			}
		}
		_triangle_count /= 3u;
	}
#pragma endregion
	//----------------------------------------------------------------------SkinedMesh---------------------------------------------------------------------------
}
