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
			mesh->Apply();
		else
		{
			// Synthetic raster-only meshes intentionally do not build CPU triangle/BVH data.
			mesh->_triangle_count = triangle_count;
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
		_derived_data_ready = false;
		++_geometry_revision;
	}
	void Mesh::AddSubmesh(HeapVector<u32, EMemoryTag::kResource> &&indices)
	{
		Submesh submesh(ID());
		MoveRangeToOwned(submesh._indices, indices);
		_submeshes.emplace_back(std::move(submesh));
		_derived_data_ready = false;
		++_geometry_revision;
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
		std::span<const Vector3f> normals, std::span<const Vector2f> uv0, std::span<const u32> indices,
		Vector<AABB> &triangle_bounds, Vector<TriangleData> &triangle_data)
	{
		for (u64 i = start_triangle_index; i < end_triangle_index; i++)
		{
			u32 index0 = indices[i * 3 + 0];
			u32 index1 = indices[i * 3 + 1];
			u32 index2 = indices[i * 3 + 2];
			Vector3f v0 = vertices[index0];
			Vector3f v1 = vertices[index1];
			Vector3f v2 = vertices[index2];
			AABB aabb = AABB::Infinity();
			AABB::Encapsulate(aabb, v0);
			AABB::Encapsulate(aabb, v1);
			AABB::Encapsulate(aabb, v2);
			triangle_bounds[i] = aabb;
			triangle_data[i].v0 = v0;
			triangle_data[i].v1 = v1;
			triangle_data[i].v2 = v2;
			if (normals.size())
			{
				triangle_data[i].n0 = normals[index0];
				triangle_data[i].n1 = normals[index1];
				triangle_data[i].n2 = normals[index2];
			}
			if (uv0.size())
			{
				triangle_data[i].uv0 = uv0[index0];
				triangle_data[i].uv1 = uv0[index1];
				triangle_data[i].uv2 = uv0[index2];
			}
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
            TIMER_BLOCK(std::format("Mesh::Generate Bounds and BVH({})", _name))
			u32 global_triangle_offset = 0u;
			for (u16 submesh_index = 0u; submesh_index < static_cast<u16>(_submeshes.size()); ++submesh_index)
			{
				auto &submesh = _submeshes[submesh_index];
				const u32 triangle_count = static_cast<u32>(submesh._indices.size() / 3u);
				if (triangle_count == 0u)
					continue;

				Vector<AABB> local_triangle_bounds(triangle_count);
				Vector<TriangleData> local_triangle_data(triangle_count);
				CalculateTriangleBounds(0, triangle_count, GetVertices(), GetNormals(), GetUVs(0),
                    std::span<const u32>(submesh._indices.data(), submesh._indices.size()), local_triangle_bounds, local_triangle_data);

				BVHBuilder builder(local_triangle_bounds);
				auto result = builder.Build();

				HeapVector<u32, EMemoryTag::kResource> reordered_indices(submesh._indices.size());
				for (u32 new_idx = 0u; new_idx < result._reordered_indices.size(); ++new_idx)
				{
					const u32 old_idx = result._reordered_indices[new_idx];
					_triangle_data.push_back(local_triangle_data[old_idx]);
					_triangle_bounds.push_back(local_triangle_bounds[old_idx]);

					const u32 old_base = old_idx * 3u;
					const u32 new_base = new_idx * 3u;
					reordered_indices[new_base + 0u] = submesh._indices[old_base + 0u];
					reordered_indices[new_base + 1u] = submesh._indices[old_base + 1u];
					reordered_indices[new_base + 2u] = submesh._indices[old_base + 2u];
				}
				MoveRangeToOwned(submesh._indices, reordered_indices);

				_submesh_bvh_node_ranges[submesh_index] = Vector2UInt{ static_cast<u32>(_bvh_nodes.size()), static_cast<u32>(result._nodes.size()) };
				_bvh_nodes.insert(_bvh_nodes.end(), result._nodes.begin(), result._nodes.end());
				global_triangle_offset += triangle_count;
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
	void Mesh::BuildDerivedData()
	{
	    CpuDiagnosticScope diagnostic_scope("mesh.build_derived_data");
	    PROFILE_BLOCK_CPU("mesh.build_derived_data");
		_derived_data_ready = false;
		GenerateTriangleBounds();
		++_geometry_revision;
		CpuDiagnosticCollector::Count("mesh.derived_triangles", _triangle_count);
		CpuDiagnosticCollector::Count("mesh.derived_vertices", _vertices.size());
	}

	void Mesh::Apply()
	{
		if (!_derived_data_ready)
			BuildDerivedData();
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

	void SkeletonMesh::Apply()
	{
		if (!_derived_data_ready)
			BuildDerivedData();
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
		if (_vertices.size() && !_derived_data_ready)
		{
			_triangle_data.resize(_triangle_count);
			u64 tri_index = 0u;
			for (u64 i = 0u; i < _submeshes.size(); i++)
			{
				const auto &indices = GetIndices((u16)i);
				for (u64 j = 0; j + 2 < indices.size(); j += 3)
				{
					_triangle_data[tri_index].v0 = _vertices[indices[j + 0]];
					_triangle_data[tri_index].v1 = _vertices[indices[j + 1]];
					_triangle_data[tri_index].v2 = _vertices[indices[j + 2]];
					_triangle_data[tri_index].n0 = _normals[indices[j + 0]];
					_triangle_data[tri_index].n1 = _normals[indices[j + 1]];
					_triangle_data[tri_index].n2 = _normals[indices[j + 2]];
					_triangle_data[tri_index].uv0 = _uvs[0][indices[j + 0]];
					_triangle_data[tri_index].uv1 = _uvs[0][indices[j + 1]];
					_triangle_data[tri_index].uv2 = _uvs[0][indices[j + 2]];
					++tri_index;
				}
			}
		}
	}
#pragma endregion
	//----------------------------------------------------------------------SkinedMesh---------------------------------------------------------------------------
}
