#include "Framework/Common/Log.h"
#include "Render/RenderingData.h"
#include "Render/ShaderNameRegistry.h"
#include "Animation/SkinningSystem.h"
#include "Framework/Common/JobSystem.h"
#include "Render/Shader.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/MaterialDrawState.h"
#include "Render/RenderConstants.h"
#include "Render/RenderGraph/RenderGraph.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace Ailu::ECS
{
    namespace
    {
        constexpr i32 kInvalidBindlessIndex = -1;

        bool VertexStreamsReady(Render::VertexBuffer *buffer)
        {
            if (buffer == nullptr || !buffer->IsReady())
                return false;
            for (u8 stream = 0u; stream < buffer->GetLayout().GetStreamCount(); ++stream)
            {
                auto *gpu_stream = buffer->GetGpuStream(stream);
                if (gpu_stream != nullptr && !gpu_stream->IsReady())
                    return false;
            }
            return true;
        }

        bool SkinOutputReady(Render::GPUBuffer *buffer)
        {
            return buffer != nullptr && buffer->IsReady() && buffer->GetBindlessSRVIndex() != kInvalidBindlessIndex &&
                   buffer->GetBindlessUAVIndex() != kInvalidBindlessIndex;
        }

        void SkinTask(Render::SkeletonMesh *mesh, const Vector<Matrix4x4f> &pose_palette, Vector3f *vertices,
                      Vector3f *normals, Vector4f *tangents, u32 begin, u32 end)
        {
            PROFILE_BLOCK_CPU("SkinTask")
            const auto bone_weights = mesh->GetBoneWeights();
            const auto bone_indices = mesh->GetBoneIndices();
            // Previous vertices are motion-vector history. Skinning always starts from the immutable bind pose.
            const auto source_vertices = mesh->GetVertices();
            const auto source_normals = mesh->GetNormals();
            const auto source_tangents = mesh->GetTangents();
            for (u32 index = begin; index < end; ++index)
            {
                if (index >= bone_weights.size() || index >= bone_indices.size() || index >= source_vertices.size())
                    continue;

                Vector3f skinned_position = Vector3f::kZero;
                Vector3f skinned_normal = Vector3f::kZero;
                Vector3f skinned_tangent = Vector3f::kZero;
                f32 valid_weight = 0.0f;
                const auto &weights = bone_weights[index];
                const auto &indices = bone_indices[index];
                for (u16 influence = 0u; influence < 4u; ++influence)
                {
                    if (weights[influence] <= 0.0f)
                        continue;
                    const u16 joint_index = indices[influence];
                    if (joint_index >= pose_palette.size())
                        continue;
                    skinned_position +=
                        weights[influence] * TransformCoord(pose_palette[joint_index], source_vertices[index]);
                    if (normals != nullptr && index < source_normals.size())
                        skinned_normal += weights[influence] *
                                          TransformNormal(pose_palette[joint_index], source_normals[index]);
                    if (tangents != nullptr && index < source_tangents.size())
                        skinned_tangent += weights[influence] *
                                           TransformNormal(pose_palette[joint_index], source_tangents[index].xyz);
                    valid_weight += weights[influence];
                }
                vertices[index] = valid_weight > Math::kFloatEpsilon ? skinned_position : source_vertices[index];
                if (normals != nullptr && index < source_normals.size())
                    normals[index] = valid_weight > Math::kFloatEpsilon ? Normalize(skinned_normal) :
                                                                            source_normals[index];
                if (tangents != nullptr && index < source_tangents.size())
                {
                    Vector4f tangent = source_tangents[index];
                    if (valid_weight > Math::kFloatEpsilon)
                    {
                        const Vector3f normalized_tangent = Normalize(skinned_tangent);
                        tangent.x = normalized_tangent.x;
                        tangent.y = normalized_tangent.y;
                        tangent.z = normalized_tangent.z;
                    }
                    tangents[index] = tangent;
                }
            }
        }
    }

    SkinningSystem::~SkinningSystem()
    {
        // The Scene/preview owner joins render recording before retirement. This borrowed selection must not outlive its cache.
        if (s_active_system == this)
            s_active_system = nullptr;
        // CPU jobs capture cache-array pointers; join them before member destruction. GPU buffers retain the existing RHI fence retirement.
        Clear();
    }

    bool SkinningSystem::BeginFrame()
    {
        // A failed new runtime generation cannot leave a previous owner selected. A false result below still selects valid CPU fallback.
        s_active_system = nullptr;
        Clear();
        ++_frame_index;
        _jobs.clear();
        _job_handles.clear();
        _palette_data.clear();
        _pose_offsets.clear();
        _entity_poses.clear();
        _entity_handles.clear();
        _output_handles.clear();
        _recorded = false;
        _gpu_enabled = g_engine_config._enable_compute_skinning && EnsureComputeShader() && EnsureStructuredBuffers();
        s_active_system = this;

        for (auto it = _cache.begin(); it != _cache.end();)
        {
            if (_frame_index > it->second._last_used_frame + kCacheKeepFrames)
            {
                LOG_INFO("Compute skin cache evict: frame={}, mesh_id={}, entity={}, skin_id={}, last_used_frame={}",
                         _frame_index, it->first._mesh_id, it->first._entity_id, it->second._handle._id,
                         it->second._last_used_frame);
                _handles.erase(it->second._handle._id);
                it = _cache.erase(it);
            }
            else
                ++it;
        }
        return _gpu_enabled;
    }

    PoseHandle SkinningSystem::CreatePoseHandle()
    {
        return PoseHandle{_next_pose_id++};
    }

    void SkinningSystem::UploadPose(PoseHandle handle, std::span<const Matrix4x4f> pose_palette)
    {
        if (!_gpu_enabled || !handle.IsValid() || pose_palette.empty())
            return;
        if (pose_palette.size() > kMaxPaletteBones || _palette_data.size() + pose_palette.size() > kMaxPaletteBones)
        {
            LOG_WARNING("Compute skinning palette is too large: {} bones", pose_palette.size());
            return;
        }
        auto &pose_snapshot = _pose_snapshots[handle._id];
        bool pose_changed = pose_snapshot.size() != pose_palette.size();
        if (!pose_changed)
            pose_changed = !std::equal(pose_snapshot.begin(), pose_snapshot.end(), pose_palette.begin());
        if (pose_changed)
        {
            pose_snapshot.assign(pose_palette.begin(), pose_palette.end());
            ++_pose_versions[handle._id];
        }
        const u32 offset = static_cast<u32>(_palette_data.size());
        _pose_offsets[handle._id] = offset;
        _palette_data.insert(_palette_data.end(), pose_palette.begin(), pose_palette.end());
    }

    void SkinningSystem::SetEntityPose(u32 entity, PoseHandle pose_handle)
    {
        if (pose_handle.IsValid())
            _entity_poses[entity] = pose_handle;
    }

    Ref<Render::GPUBuffer> SkinningSystem::CreateOutputBuffer(u32 vertex_count, u32 element_size, const String &name)
    {
        Render::BufferDesc desc;
        desc._element_num = vertex_count;
        desc._element_size = element_size;
        desc._size = vertex_count * element_size;
        desc._target = static_cast<Render::EGPUBufferTarget>(Render::kVertex | Render::kStructured);
        desc._is_create_srv = true;
        desc._is_create_uav = true;
        desc._is_random_write = true;
        // No initial data or counter: establish native allocation/views without waiting for GPU work.
        return Render::GPUBuffer::CreateSync(desc, name);
    }

    SkinningSystem::SkinCacheEntry *SkinningSystem::FindEntry(SkinHandle handle)
    {
        const auto handle_it = _handles.find(handle._id);
        if (handle_it == _handles.end())
            return nullptr;
        const auto cache_it = _cache.find(handle_it->second);
        return cache_it == _cache.end() ? nullptr : &cache_it->second;
    }

    const SkinningSystem::SkinCacheEntry *SkinningSystem::FindEntry(SkinHandle handle) const
    {
        const auto handle_it = _handles.find(handle._id);
        if (handle_it == _handles.end())
            return nullptr;
        const auto cache_it = _cache.find(handle_it->second);
        return cache_it == _cache.end() ? nullptr : &cache_it->second;
    }

    SkinningSystem::SkinCacheEntry *SkinningSystem::CreateEntry(Render::SkeletonMesh *mesh, PoseHandle pose_handle,
                                                                  SkinCacheKey key)
    {
        (void)pose_handle;
        auto source = mesh != nullptr ? mesh->GetVertexBuffer().get() : nullptr;
        if (source == nullptr || mesh->GetVertexCount() == 0u)
            return nullptr;

        const u32 vertex_count = mesh->GetVertexCount();
        auto entry = SkinCacheEntry{};
        entry._mesh = mesh;
        entry._vertex_count = vertex_count;
        entry._last_used_frame = _frame_index;
        entry._handle = SkinHandle{_next_skin_id++};
        entry._position_buffer = CreateOutputBuffer(vertex_count, sizeof(Vector3f),
                                                     std::format("{}_SkinPosition_{}", mesh->Name(), entry._handle._id));
        entry._previous_position_buffer = CreateOutputBuffer(vertex_count, sizeof(Vector3f),
            std::format("{}_SkinPreviousPosition_{}", mesh->Name(), entry._handle._id));
        if (mesh->GetNormalStream() >= 0)
            entry._normal_buffer = CreateOutputBuffer(vertex_count, sizeof(Vector3f),
                                                      std::format("{}_SkinNormal_{}", mesh->Name(), entry._handle._id));
        if (mesh->GetTangentStream() >= 0)
            entry._tangent_buffer = CreateOutputBuffer(vertex_count, sizeof(Vector4f),
                                                       std::format("{}_SkinTangent_{}", mesh->Name(), entry._handle._id));
        if (entry._position_buffer == nullptr || entry._previous_position_buffer == nullptr ||
            (mesh->GetNormalStream() >= 0 && entry._normal_buffer == nullptr) ||
            (mesh->GetTangentStream() >= 0 && entry._tangent_buffer == nullptr))
            return nullptr;

        entry._vertex_buffer = Render::VertexBuffer::Create(source->GetLayout(),
                                                                  std::format("{}_SkinOutput_{}", mesh->Name(),
                                                                              entry._handle._id));
        if (entry._vertex_buffer == nullptr)
            return nullptr;

        for (u8 stream = 0u; stream < source->GetLayout().GetStreamCount(); ++stream)
        {
            const u32 stream_size = vertex_count * source->GetLayout().GetStride(stream);
            const auto &layout = source->GetLayout();
            const auto &desc = layout.GetBufferDesc();
            const auto desc_it = std::find_if(desc.begin(), desc.end(), [stream](const auto &element)
                                              { return element.Stream == stream; });
            if (desc_it == desc.end())
                continue;

            if (desc_it->_semantic == Render::EVertexSemantic::kPosition)
                entry._vertex_buffer->SetGpuStream(entry._position_buffer.get(), stream_size, stream);
            else if (desc_it->_semantic == Render::EVertexSemantic::kTexcoord1)
                entry._vertex_buffer->SetGpuStream(entry._position_buffer.get(), stream_size, stream);
            else if (desc_it->_semantic == Render::EVertexSemantic::kNormal && entry._normal_buffer != nullptr)
                entry._vertex_buffer->SetGpuStream(entry._normal_buffer.get(), stream_size, stream);
            else if (desc_it->_semantic == Render::EVertexSemantic::kTangent && entry._tangent_buffer != nullptr)
                entry._vertex_buffer->SetGpuStream(entry._tangent_buffer.get(), stream_size, stream);
            else if (auto *gpu_stream = source->GetGpuStream(stream); gpu_stream != nullptr)
                entry._vertex_buffer->SetGpuStream(gpu_stream, stream_size, stream);
            else
                entry._vertex_buffer->SetStream(source->GetStream(stream), stream_size, stream, false);
        }
        Render::GraphicsContext::Get().CreateResource(entry._vertex_buffer.get());
        auto [cache_it, inserted] = _cache.emplace(key, std::move(entry));
        if (!inserted)
            return &cache_it->second;
        _handles[cache_it->second._handle._id] = key;
        return &cache_it->second;
    }

    void SkinningSystem::UpdatePositionStreams(SkinCacheEntry &entry, bool use_previous)
    {
        const auto &layout = entry._vertex_buffer->GetLayout();
        for (const auto &element : layout.GetBufferDesc())
        {
            Render::GPUBuffer *buffer = nullptr;
            if (element._semantic == Render::EVertexSemantic::kPosition)
                buffer = entry._position_buffer.get();
            else if (element._semantic == Render::EVertexSemantic::kTexcoord1)
                buffer = use_previous ? entry._previous_position_buffer.get() : entry._position_buffer.get();
            else if (element._semantic == Render::EVertexSemantic::kNormal)
                buffer = entry._normal_buffer.get();
            else if (element._semantic == Render::EVertexSemantic::kTangent)
                buffer = entry._tangent_buffer.get();
            if (buffer != nullptr)
                entry._vertex_buffer->SetGpuStream(buffer, entry._vertex_count * layout.GetStride(element.Stream),
                                                  element.Stream);
        }
    }

    SkinHandle SkinningSystem::Acquire(Render::SkeletonMesh *mesh, PoseHandle pose_handle, u32 entity)
    {
        // CalculateDispatchNum currently accepts u16 task counts; do not allocate for an unsupported vertex count.
        if (!_gpu_enabled || mesh == nullptr || !pose_handle.IsValid() || mesh->GetVertexCount() > (std::numeric_limits<u16>::max)())
            return {};
        const auto pose_it = _pose_offsets.find(pose_handle._id);
        const auto snapshot_it = _pose_snapshots.find(pose_handle._id);
        if (pose_it == _pose_offsets.end() || snapshot_it == _pose_snapshots.end() ||
            pose_it->second + snapshot_it->second.size() > _palette_data.size() ||
            !VertexStreamsReady(mesh->GetVertexBuffer().get()))
            return {};

        const i32 position_srv = mesh->GetBindlessVertexStreamIndex(Render::EVertexSemantic::kPosition);
        const i32 normal_srv = mesh->GetBindlessVertexStreamIndex(Render::EVertexSemantic::kNormal);
        const i32 tangent_srv = mesh->GetBindlessVertexStreamIndex(Render::EVertexSemantic::kTangent);
        const i32 bone_index_srv = mesh->GetBindlessVertexStreamIndex(Render::EVertexSemantic::kBoneIndex);
        const i32 bone_weight_srv = mesh->GetBindlessVertexStreamIndex(Render::EVertexSemantic::kBoneWeight);
        if (position_srv == kInvalidBindlessIndex || bone_index_srv == kInvalidBindlessIndex ||
            bone_weight_srv == kInvalidBindlessIndex || (mesh->GetNormalStream() >= 0 && normal_srv == kInvalidBindlessIndex) ||
            (mesh->GetTangentStream() >= 0 && tangent_srv == kInvalidBindlessIndex))
            return {};

        const auto key = SkinCacheKey{mesh->ID(), entity};
        auto cache_it = _cache.find(key);
        if (cache_it == _cache.end())
        {
            LOG_INFO("Compute skin cache miss: frame={}, entity={}, mesh_id={}, cache_size={}",
                     _frame_index, entity, key._mesh_id, _cache.size());
        }
        SkinCacheEntry *entry = cache_it == _cache.end() ? CreateEntry(mesh, pose_handle, key) : &cache_it->second;
        if (entry == nullptr || !VertexStreamsReady(entry->_vertex_buffer.get()))
            return {};
        if (std::find(_job_handles.begin(), _job_handles.end(), entry->_handle) != _job_handles.end())
            return IsOutputSelected(*entry) ? entry->_handle : SkinHandle{};
        const u64 pose_version = _pose_versions[pose_handle._id];
        if (entry->_output_valid && entry->_output_producer == SkinOutputProducer::kGpu &&
            entry->_gpu_pose_handle == pose_handle && entry->_gpu_pose_version == pose_version)
        {
            entry->_last_used_frame = _frame_index;
            _entity_handles[entity] = entry->_handle;
            UpdatePositionStreams(*entry, false);
            return entry->_handle;
        }
        if (_recorded || _jobs.size() >= kMaxSkinningJobs)
            return {};
        auto position_output = entry->_output_valid ? entry->_previous_position_buffer : entry->_position_buffer;
        auto normal_output = entry->_normal_buffer;
        auto tangent_output = entry->_tangent_buffer;
        // Immutable CPU upload versions remain replayable by later draw/readback commands. Never GPU-write that backing.
        const auto stage_gpu_output = [&](Ref<Render::GPUBuffer> &output, u32 element_size, const char *semantic)
        {
            if (output != nullptr && output->CurrentDataVersion().IsValid())
                output = CreateOutputBuffer(entry->_vertex_count, element_size,
                    std::format("{}_Skin{}_{}_{}", mesh->Name(), semantic, entry->_handle._id, entry->_next_skin_version + 1u));
        };
        stage_gpu_output(position_output, sizeof(Vector3f), "Position");
        stage_gpu_output(normal_output, sizeof(Vector3f), "Normal");
        stage_gpu_output(tangent_output, sizeof(Vector4f), "Tangent");
        if (!SkinOutputReady(position_output.get()) || !SkinOutputReady(entry->_position_buffer.get()) ||
            !SkinOutputReady(entry->_previous_position_buffer.get()) ||
            (normal_output != nullptr && !SkinOutputReady(normal_output.get())) ||
            (tangent_output != nullptr && !SkinOutputReady(tangent_output.get())))
            return {};

        SkinningJobData job;
        job._position_srv = static_cast<u32>(position_srv);
        job._normal_srv = normal_srv >= 0 ? static_cast<u32>(normal_srv) : Render::RenderConstants::kInvalidBindlessHandle;
        job._tangent_srv = tangent_srv >= 0 ? static_cast<u32>(tangent_srv) : Render::RenderConstants::kInvalidBindlessHandle;
        job._bone_index_srv = static_cast<u32>(bone_index_srv);
        job._bone_weight_srv = static_cast<u32>(bone_weight_srv);
        job._position_uav = static_cast<u32>(position_output->GetBindlessUAVIndex());
        job._normal_uav = normal_output != nullptr ?
            static_cast<u32>(normal_output->GetBindlessUAVIndex()) : Render::RenderConstants::kInvalidBindlessHandle;
        job._tangent_uav = tangent_output != nullptr ?
            static_cast<u32>(tangent_output->GetBindlessUAVIndex()) : Render::RenderConstants::kInvalidBindlessHandle;
        job._palette_offset = pose_it->second;
        job._vertex_count = mesh->GetVertexCount();
        job._vertex_offset = 0u;
        _jobs.emplace_back(job);
        _job_handles.emplace_back(entry->_handle);

        const bool use_previous = entry->_output_valid && entry->_last_used_frame + 1u == _frame_index;
        if (entry->_output_valid)
        {
            entry->_previous_position_buffer = std::move(position_output);
            std::swap(entry->_position_buffer, entry->_previous_position_buffer);
        }
        else
            entry->_position_buffer = std::move(position_output);
        entry->_normal_buffer = std::move(normal_output);
        entry->_tangent_buffer = std::move(tangent_output);
        UpdatePositionStreams(*entry, use_previous);
        entry->_last_used_frame = _frame_index;
        _entity_handles[entity] = entry->_handle;
        entry->_output_valid = false;
        entry->_scheduled_frame = _frame_index;
        entry->_scheduled_use_previous = use_previous;
        entry->_scheduled_pose_handle = pose_handle;
        entry->_scheduled_pose_version = pose_version;
        // Reserve a unique selection generation; only ready GPU recording or initialized CPU fallback can commit it.
        entry->_scheduled_skin_version = ++entry->_next_skin_version;
        return entry->_handle;
    }

    void SkinningSystem::PrepareVisibleSkinning(const Render::CullResult &cull_results)
    {
        if (!_gpu_enabled)
            return;
        for (const auto &[queue, objects] : cull_results)
        {
            (void)queue;
            for (const auto &object : objects)
            {
                auto *mesh = dynamic_cast<Render::SkeletonMesh *>(object._mesh);
                const auto pose_it = _entity_poses.find(object._entity);
                if (mesh != nullptr && pose_it != _entity_poses.end())
                    Acquire(mesh, pose_it->second, object._entity);
            }
        }
    }

    bool SkinningSystem::EnsureStructuredBuffers()
    {
        if (_palette_buffer == nullptr)
        {
            Render::BufferDesc desc;
            desc._element_num = kMaxPaletteBones;
            desc._element_size = sizeof(Matrix4x4f);
            desc._size = kMaxPaletteBones * sizeof(Matrix4x4f);
            desc._target = Render::kStructured;
            _palette_buffer = Render::GPUBuffer::CreateSync(desc, "ComputeSkinning_Palette");
        }
        if (_job_buffer == nullptr)
        {
            Render::BufferDesc desc;
            desc._element_num = kMaxSkinningJobs;
            desc._element_size = sizeof(SkinningJobData);
            desc._size = kMaxSkinningJobs * sizeof(SkinningJobData);
            desc._target = Render::kStructured;
            _job_buffer = Render::GPUBuffer::CreateSync(desc, "ComputeSkinning_Jobs");
        }
        return _palette_buffer != nullptr && _palette_buffer->IsReady() && _job_buffer != nullptr && _job_buffer->IsReady();
    }

    void SkinningSystem::DiscardScheduledGpuOutputs()
    {
        for (const SkinHandle handle : _job_handles)
        {
            auto *entry = FindEntry(handle);
            if (entry != nullptr && entry->_scheduled_frame != 0u)
            {
                entry->_scheduled_frame = 0u;
                entry->_output_valid = false;
            }
        }
    }

    void SkinningSystem::FallbackScheduledGpuOutputs()
    {
        for (const SkinHandle handle : _job_handles)
        {
            auto *entry = FindEntry(handle);
            if (entry == nullptr || entry->_scheduled_frame != _frame_index)
                continue;
            const auto pose = _pose_snapshots.find(entry->_scheduled_pose_handle._id);
            if (pose == _pose_snapshots.end())
                throw std::logic_error("Scheduled skinning output lost its owned pose snapshot");
            const u64 selected_version = entry->_scheduled_skin_version;
            const bool use_previous = entry->_scheduled_use_previous;
            entry->_scheduled_frame = 0u;
            Submit(static_cast<Render::SkeletonMesh *>(entry->_mesh), pose->second, kDefaultVerticesPerTask,
                   _handles.at(handle._id)._entity_id);
            // Publish the intended pose into the same selected backing before later Draw/BuildAS commands capture their versions.
            entry->_scheduled_skin_version = selected_version;
            UpdatePositionStreams(*entry, use_previous);
        }
        WaitFor();
    }

    void SkinningSystem::ImportSelectedOutputs(Render::RDG::RenderGraph &graph)
    {
        for (const auto &[entity, handle] : _entity_handles)
        {
            (void)entity;
            const auto *entry = FindEntry(handle);
            if (entry == nullptr || !IsOutputSelected(*entry))
                continue;
            _output_handles.emplace_back(graph.Import(entry->_position_buffer.get()));
            _output_handles.emplace_back(graph.Import(entry->_previous_position_buffer.get()));
            if (entry->_normal_buffer != nullptr)
                _output_handles.emplace_back(graph.Import(entry->_normal_buffer.get()));
            if (entry->_tangent_buffer != nullptr)
                _output_handles.emplace_back(graph.Import(entry->_tangent_buffer.get()));
        }
    }

    bool SkinningSystem::IsOutputSelected(const SkinCacheEntry &entry) const noexcept
    {
        return entry._last_used_frame == _frame_index && (entry._output_valid || (entry._scheduled_frame != 0u && entry._scheduled_frame == _frame_index));
    }

    bool SkinningSystem::EnsureComputeShader()
    {
        if (_compute_shader == nullptr)
            _compute_shader = AssetSystem::Get().Load<Render::ComputeShader>(
                "Shaders/hlsl/Compute/compute_skinning.alasset");
        if (_compute_shader == nullptr)
            return false;
        const auto compute_shader_snapshot = _compute_shader.Get();
        if (!compute_shader_snapshot->IsKernelValid(_kernel))
            _kernel = compute_shader_snapshot->FindKernel("Skinning");
        if (!compute_shader_snapshot->IsKernelValid(_kernel))
            return false;
        const auto variant = compute_shader_snapshot->ActiveVariant(_kernel);
        return compute_shader_snapshot->GetKernelVariantState(_kernel, variant) == Render::EShaderVariantState::kReady &&
               compute_shader_snapshot->GetKernelVariantCompilationState(_kernel, variant) == Render::EShaderVariantState::kReady;
    }

    void SkinningSystem::RecordRenderGraph(Render::RDG::RenderGraph &graph, Render::RenderPassContext &data)
    {
        (void)data;
        _output_handles.clear();
        if (!_gpu_enabled || _recorded || _jobs.empty())
        {
            ImportSelectedOutputs(graph);
            return;
        }
        if (!EnsureComputeShader() || !EnsureStructuredBuffers() || _palette_data.empty())
        {
            FallbackScheduledGpuOutputs();
            ImportSelectedOutputs(graph);
            _recorded = true;
            return;
        }
        // Reused and CPU-produced outputs still need imports in every view graph, even when no job writes them.
        for (const auto &[entity, handle] : _entity_handles)
        {
            (void)entity;
            const auto *entry = FindEntry(handle);
            if (entry == nullptr || !IsOutputSelected(*entry) || entry->_scheduled_frame == _frame_index)
                continue;
            _output_handles.emplace_back(graph.Import(entry->_position_buffer.get()));
            _output_handles.emplace_back(graph.Import(entry->_previous_position_buffer.get()));
            if (entry->_normal_buffer != nullptr)
                _output_handles.emplace_back(graph.Import(entry->_normal_buffer.get()));
            if (entry->_tangent_buffer != nullptr)
                _output_handles.emplace_back(graph.Import(entry->_tangent_buffer.get()));
        }
        _palette_buffer->SetData(_palette_data);
        _job_buffer->SetData(_jobs);
        const auto palette_handle = graph.Import(_palette_buffer.get());
        const auto job_handle = graph.Import(_job_buffer.get());
        graph.AddPass("ComputeSkinning", Render::RDG::PassDesc(Render::RDG::EPassType::kCompute),
                      [this, palette_handle, job_handle](Render::RDG::RenderGraphBuilder &builder)
                      {
                          builder.Read(palette_handle, Render::EResourceUsage::kReadSRV);
                          builder.Read(job_handle, Render::EResourceUsage::kReadSRV);
                          for (size_t i = 0u; i < _jobs.size(); ++i)
                          {
                              const auto *entry = FindEntry(_job_handles[i]);
                              if (entry == nullptr)
                                  continue;
                              auto *source_vertex_buffer = entry->_mesh->GetVertexBuffer().get();
                              builder.Read(builder.Import(source_vertex_buffer), Render::EResourceUsage::kReadSRV);
                              const u8 stream_count = source_vertex_buffer->GetLayout().GetStreamCount();
                              for (u8 stream = 0u; stream < stream_count; ++stream)
                              {
                                  if (auto *source_stream = source_vertex_buffer->GetGpuStream(stream);
                                      source_stream != nullptr)
                                      builder.Read(builder.Import(source_stream),
                                                   Render::EResourceUsage::kReadSRV);
                              }
                              const auto output_handle = builder.Write(builder.Import(entry->_position_buffer.get()),
                                                                        Render::EResourceUsage::kWriteUAV);
                              _output_handles.emplace_back(output_handle);
                              _output_handles.emplace_back(builder.Import(entry->_previous_position_buffer.get()));
                              if (entry->_normal_buffer != nullptr)
                                  _output_handles.emplace_back(
                                      builder.Write(builder.Import(entry->_normal_buffer.get()),
                                                    Render::EResourceUsage::kWriteUAV));
                              if (entry->_tangent_buffer != nullptr)
                                  _output_handles.emplace_back(
                                      builder.Write(builder.Import(entry->_tangent_buffer.get()),
                                                    Render::EResourceUsage::kWriteUAV));
                          }
                      },
                      [this, palette_handle, job_handle](Render::RDG::RenderGraph &render_graph,
                                                         Render::CommandBuffer *cmd,
                                                         const Render::RenderPassContext &render_data)
                      {
                          (void)render_graph;
                          (void)render_data;
                          if (!EnsureComputeShader())
                          {
                              FallbackScheduledGpuOutputs();
                              return;
                          }
                          const auto compute_shader_snapshot = _compute_shader.Get();
                          // The pass owns command-local overrides; it never mutates the shared ComputeShader bindings.
                          HashMap<Render::ShaderPropertyId, Render::CommandResourceBinding> resources;
                          resources[Render::ShaderPropertyRegistry::Get().Intern("_bone_palette")] =
                              {_palette_buffer.get(), Render::EBindResDescType::kBuffer, {}};
                          resources[Render::ShaderPropertyRegistry::Get().Intern("_skinning_jobs")] =
                              {_job_buffer.get(), Render::EBindResDescType::kBuffer, {}};
                          cmd->SetGlobalBuffer("_bone_palette", _palette_buffer.get());
                          cmd->SetGlobalBuffer("_skinning_jobs", _job_buffer.get());
                          Render::ComputeDispatchSnapshot readiness;
                          compute_shader_snapshot->CaptureDispatchState(_kernel, readiness, &resources);
                          if (!readiness._is_ready)
                          {
                              FallbackScheduledGpuOutputs();
                              LOG_WARNING("Compute skinning used completed CPU fallback for an unavailable dispatch snapshot");
                              return;
                          }
                          const u32 max_vertices = std::max_element(_jobs.begin(), _jobs.end(),
                                                                     [](const auto &lhs, const auto &rhs)
                                                                     { return lhs._vertex_count < rhs._vertex_count; })->_vertex_count;
                          auto [group_x, group_y, group_z] = compute_shader_snapshot->CalculateDispatchNum(
                              _kernel, static_cast<u16>(std::min(max_vertices, 65535u)),
                              static_cast<u16>(_jobs.size()), 1u);
                          cmd->Dispatch(compute_shader_snapshot.get(), _kernel, group_x, group_y, group_z);
                          // The same sequential bindings were ready at recording; this is not GPU completion.
                          for (const SkinHandle handle : _job_handles)
                          {
                              auto *entry = FindEntry(handle);
                              if (entry == nullptr || entry->_scheduled_frame != _frame_index)
                                  continue;
                              entry->_gpu_pose_handle = entry->_scheduled_pose_handle;
                              entry->_gpu_pose_version = entry->_scheduled_pose_version;
                              entry->_skin_version = entry->_scheduled_skin_version;
                              entry->_scheduled_frame = 0u;
                              entry->_output_producer = SkinOutputProducer::kGpu;
                              entry->_output_valid = true;
                          }
                          (void)palette_handle;
                          (void)job_handle;
                      });
        _recorded = true;
    }

    Render::VertexBuffer *SkinningSystem::GetVertexBuffer(SkinHandle handle) const
    {
        const auto *entry = FindEntry(handle);
        return entry != nullptr && IsOutputSelected(*entry) ? entry->_vertex_buffer.get() : nullptr;
    }

    Render::VertexBuffer *SkinningSystem::ResolveVertexBuffer(Render::Mesh *mesh, u32 entity)
    {
        if (s_active_system == nullptr || mesh == nullptr)
            return nullptr;
        const auto handle_it = s_active_system->_entity_handles.find(entity);
        if (handle_it == s_active_system->_entity_handles.end())
            return nullptr;
        const auto *entry = s_active_system->FindEntry(handle_it->second);
        return entry != nullptr && entry->_mesh == mesh && s_active_system->IsOutputSelected(*entry) ? entry->_vertex_buffer.get() : nullptr;
    }

    u64 SkinningSystem::ResolveSkinVersion(Render::Mesh *mesh, u32 entity)
    {
        if (s_active_system == nullptr || mesh == nullptr)
            return 0u;
        const auto handle_it = s_active_system->_entity_handles.find(entity);
        if (handle_it == s_active_system->_entity_handles.end())
            return 0u;
        const auto *entry = s_active_system->FindEntry(handle_it->second);
        if (entry == nullptr || entry->_mesh != mesh || !s_active_system->IsOutputSelected(*entry))
            return 0u;
        // Render consumers need the selected generation before graph recording, not a claim of completed GPU work.
        return entry->_scheduled_frame == s_active_system->_frame_index ? entry->_scheduled_skin_version : entry->_skin_version;
    }

    void SkinningSystem::BeginCpuFrame()
    {
        Clear();
        ++_frame_index;
        _gpu_enabled = false;
    }

    Render::VertexBuffer *SkinningSystem::GetVertexBuffer(const Render::SkeletonMesh *mesh, u32 entity) const
    {
        if (mesh == nullptr)
            return nullptr;
        const auto entry = _cache.find(SkinCacheKey{mesh->ID(), entity});
        if (entry == _cache.end() || entry->second._mesh != mesh || entry->second._last_used_frame != _frame_index ||
            !entry->second._output_valid || entry->second._cpu_upload_pending)
            return nullptr;
        return entry->second._vertex_buffer.get();
    }

    void SkinningSystem::Submit(Render::SkeletonMesh *mesh, const Vector<Matrix4x4f> &pose_palette,
                                u32 vertices_per_task, u32 entity)
    {
        if (mesh == nullptr || pose_palette.empty() || vertices_per_task == 0u)
            return;

        if (mesh->GetVertexBuffer() == nullptr)
            return;

        const auto key = SkinCacheKey{mesh->ID(), entity};
        auto cache_it = _cache.find(key);
        SkinCacheEntry *entry = cache_it == _cache.end() ? CreateEntry(mesh, {}, key) : &cache_it->second;
        if (entry == nullptr)
            return;
        if (entry->_last_used_frame == _frame_index &&
            (entry->_cpu_upload_pending || (entry->_output_valid && entry->_output_producer == SkinOutputProducer::kCpu)))
            return;
        const bool use_previous = entry->_output_valid && entry->_last_used_frame + 1u == _frame_index;
        entry->_last_used_frame = _frame_index;
        _entity_handles[entity] = entry->_handle;

        bool pose_changed = entry->_pose_snapshot.size() != pose_palette.size();
        if (!pose_changed)
            pose_changed = !std::equal(entry->_pose_snapshot.begin(), entry->_pose_snapshot.end(), pose_palette.begin());
        if (!pose_changed && entry->_output_valid && entry->_output_producer == SkinOutputProducer::kCpu)
        {
            UpdatePositionStreams(*entry, false);
            return;
        }
        if (entry->_output_valid)
            std::swap(entry->_position_buffer, entry->_previous_position_buffer);
        UpdatePositionStreams(*entry, use_previous);

        entry->_pose_snapshot.assign(pose_palette.begin(), pose_palette.end());
        entry->_output_valid = false;
        entry->_scheduled_skin_version = ++entry->_next_skin_version;
        entry->_cpu_positions.resize(mesh->GetVertexCount());
        if (mesh->GetNormalStream() >= 0)
            entry->_cpu_normals.resize(mesh->GetVertexCount());
        if (mesh->GetTangentStream() >= 0)
            entry->_cpu_tangents.resize(mesh->GetVertexCount());

        Vector3f *vertices = entry->_cpu_positions.data();
        Vector3f *normals = entry->_cpu_normals.empty() ? nullptr : entry->_cpu_normals.data();
        Vector4f *tangents = entry->_cpu_tangents.empty() ? nullptr : entry->_cpu_tangents.data();
        const u32 vertex_count = mesh->GetVertexCount();
        const u32 task_count = (vertex_count + vertices_per_task - 1u) / vertices_per_task;
        _tasks.reserve(_tasks.size() + task_count);
        for (u32 task_index = 0u; task_index < task_count; ++task_index)
        {
            const u32 begin = task_index * vertices_per_task;
            const u32 end = std::min(begin + vertices_per_task, vertex_count);
            auto wait_handle = JobSystem::Get().Dispatch(
                [mesh, pose_palette, vertices, normals, tangents, begin, end]()
                { SkinTask(mesh, pose_palette, vertices, normals, tangents, begin, end); });
            _tasks.emplace_back(MakeRef<WaitHandle>(std::move(wait_handle)));
        }
        entry->_cpu_upload_pending = true;
    }

    void SkinningSystem::WaitFor()
    {
        for (const auto &task : _tasks)
            JobSystem::Get().Wait(*task);

        for (auto &[key, entry] : _cache)
        {
            (void)key;
            if (!entry._cpu_upload_pending)
                continue;
            if (entry._position_buffer != nullptr)
                entry._position_buffer->SetData(entry._cpu_positions);
            if (entry._normal_buffer != nullptr && !entry._cpu_normals.empty())
                entry._normal_buffer->SetData(entry._cpu_normals);
            if (entry._tangent_buffer != nullptr && !entry._cpu_tangents.empty())
                entry._tangent_buffer->SetData(entry._cpu_tangents);
            entry._skin_version = entry._scheduled_skin_version;
            entry._output_producer = SkinOutputProducer::kCpu;
            entry._output_valid = true;
            entry._cpu_upload_pending = false;
        }
    }

    void SkinningSystem::Clear()
    {
        WaitFor();
        _tasks.clear();
        // A frame/graph that never recorded its scheduled dispatch cannot seed next-frame reuse.
        DiscardScheduledGpuOutputs();
    }
}
