#include "pch.h"
#include "Render/Foliage/FoliageRenderer.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Log.h"
#include "Framework/Math/Geometry.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderConstants.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "Render/ShaderFeatureInterop.h"
#include "Render/ShaderInterop.h"
#include "Render/ShadowSystem.h"
#include "Render/Texture.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <unordered_set>

namespace Ailu::Render
{
    namespace
    {
        enum EFoliageStage : u32
        {
            kShadowStage = 0u,
            kGeometryStage = 1u,
            kMotionStage = 2u,
            kWireframeStage = 3u
        };

        f32 DistanceSqPointToAABB(const Vector3f &p, const AABB &box)
        {
            const f32 dx = p.x < box._min.x ? box._min.x - p.x : (p.x > box._max.x ? p.x - box._max.x : 0.0f);
            const f32 dy = p.y < box._min.y ? box._min.y - p.y : (p.y > box._max.y ? p.y - box._max.y : 0.0f);
            const f32 dz = p.z < box._min.z ? box._min.z - p.z : (p.z > box._max.z ? p.z - box._max.z : 0.0f);
            return dx * dx + dy * dy + dz * dz;
        }

        Vector4f MakeFoliageWindOverride(const FoliageRenderInstance &instance)
        {
            // Global wind supplies direction, speed, gust and phase; the component only scales local bend response.
            return Vector4f(instance._wind_strength, 0.0f, 0.0f, 1.0f);
        }

        AABB FoliageLodLocalBounds(const FoliageRenderLod &lod)
        {
            AABB local_box(Vector3f(-0.5f, 0.0f, -0.5f), Vector3f(0.5f, 1.0f, 0.5f));
            if (lod._mesh != nullptr && !lod._mesh->BoundBox().empty())
            {
                const u16 bound_index = lod._submesh_index + 1u < lod._mesh->BoundBox().size()
                    ? static_cast<u16>(lod._submesh_index + 1u) : 0u;
                local_box = lod._mesh->GetBoundBox(bound_index);
            }
            return local_box;
        }

        bool FoliageLodUsable(const FoliageRenderLod &lod)
        {
            if (!lod._mesh || !lod._material || lod._submesh_index >= lod._mesh->SubmeshCount())
                return false;
            if (lod._mesh->GetIndicesCount(lod._submesh_index) <= 0)
                return false;
            return lod._mesh->GetVertexBuffer() != nullptr && lod._mesh->GetIndexBuffer(lod._submesh_index) != nullptr;
        }

        f32 ProjectionScaleY(const Matrix4x4f &projection)
        {
            return std::abs(projection[1][1]);
        }
    }

    class FoliageStagePass final : public RenderPass
    {
    public:
        FoliageStagePass(FoliageRenderer &owner, u32 stage, const char *name, u16 event)
            : RenderPass(name), _owner(owner), _stage(stage)
        {
            _event = static_cast<ERenderPassEvent>(event);
        }

        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data) override
        {
            _owner.RecordStage(_stage, graph, data);
        }

    private:
        FoliageRenderer &_owner;
        u32 _stage;
    };

    struct FoliageRenderer::Impl
    {
        struct InstanceKey
        {
            ObjectId _scene_id = kInvalidObjectId;
            u64 _entity_id = 0u;
            bool operator==(const InstanceKey &) const = default;
        };

        struct InstanceKeyHasher
        {
            size_t operator()(const InstanceKey &key) const noexcept
            {
                return std::hash<u64>{}(static_cast<u64>(key._scene_id)) ^ (std::hash<u64>{}(key._entity_id) << 1u);
            }
        };

        struct MaterialKey
        {
            ObjectId _material_id = kInvalidObjectId;
            bool _point_shadow = false;
            bool _indirect = false;
            bool operator==(const MaterialKey &) const = default;
        };

        struct MaterialKeyHasher
        {
            size_t operator()(const MaterialKey &key) const noexcept
            {
                return std::hash<u64>{}(static_cast<u64>(key._material_id)) ^
                    (key._point_shadow ? 0x9e3779b97f4a7c15ull : 0ull) ^
                    (key._indirect ? 0xbf58476d1ce4e5b9ull : 0ull);
            }
        };

        struct BufferCacheEntry
        {
            u64 _revision = 0u;
            u64 _last_used_frame = 0u;
            u32 _capacity_elements = 0u;
            Ref<GPUBuffer> _instance_buffer;
        };

        struct MaterialCacheEntry
        {
            u32 _source_draw_version = 0u;
            const Shader *_source_shader = nullptr;
            u64 _last_used_frame = 0u;
            Ref<Material> _derived;
        };

        struct DrawBatch
        {
            Ref<Mesh> _mesh;
            Ref<Material> _material;
            Ref<GPUBuffer> _instance_buffer;
            u16 _submesh_index = 0u;
            u32 _instance_count = 0u;
            CBufferPerObjectData _per_obj_data{};
        };

        struct GpuStageKey
        {
            u64 _view_id = 0u;
            u32 _kind = 0u; // 0 = main camera, 1 = shadow view
            u32 _index = 0u;
            bool operator==(const GpuStageKey &) const = default;
        };

        struct GpuStageKeyHasher
        {
            size_t operator()(const GpuStageKey &key) const noexcept
            {
                u64 h = std::hash<u64>{}(key._view_id);
                h ^= (static_cast<u64>(key._kind) + 0x9e3779b97f4a7c15ull + (h << 6u) + (h >> 2u));
                h ^= (static_cast<u64>(key._index) + 0x9e3779b97f4a7c15ull + (h << 6u) + (h >> 2u));
                return static_cast<size_t>(h);
            }
        };

        struct GpuComponentDispatch
        {
            Ref<GPUBuffer> _instance_buffer;
            Matrix4x4f _world = Matrix4x4f::Identity();
            u32 _item_offset = 0u;
            u32 _item_count = 0u;
        };

        struct GpuBucketDraw
        {
            Ref<Mesh> _mesh;
            Ref<Material> _material;
            Ref<GPUBuffer> _instance_buffer;
            u16 _submesh_index = 0u;
            u32 _lod_index = 0u;
            u32 _visible_offset = 0u;
            u32 _args_index = 0u;
            CBufferPerObjectData _per_obj_data{};
        };

        struct GpuStageState
        {
            Ref<GPUBuffer> _visible_indices;
            Ref<GPUBuffer> _batch_args;
            Ref<GPUBuffer> _cull_items;
            Ref<GPUBuffer> _buckets;
            Ref<GPUBuffer> _stats;
            u32 _visible_capacity = 0u;
            u32 _args_capacity = 0u;
            u32 _item_capacity = 0u;
            u32 _bucket_capacity = 0u;
            u64 _last_used_frame = 0u;
            Vector<GpuComponentDispatch> _components;
            Vector<GpuBucketDraw> _bucket_draws;
            u32 _item_count = 0u;
            u32 _bucket_count = 0u;
            u32 _candidate_instances = 0u;
            Matrix4x4f _view_proj = Matrix4x4f::Identity();
            Matrix4x4f _prev_view_proj = Matrix4x4f::Identity();
            Vector4f _camera_pos = Vector4f(0.0f, 0.0f, 0.0f, 1.0f);
            Vector4f _view_params = Vector4f(1.0f, 1.0f, 1.0f, 1.0f);
            Vector4f _prev_view_params = Vector4f(0.0f, 0.0f, 0.0f, 0.0f);
            Vector4f _cull_params = Vector4f(0.0f, 0.0f, 0.002f, 0.0f);
            bool _use_hzb = false;
            bool _empty = true;
        };

        struct FoliageHzbHistory
        {
            Matrix4x4f _view_proj = Matrix4x4f::Identity();
            Vector3f _position = Vector3f::kZero;
            Vector3f _forward = Vector3f::kForward;
            Vector3f _up = Vector3f::kUp;
            f32 _vertical_fov_degrees = 0.0f;
            f32 _aspect = 0.0f;
            f32 _near = 0.0f;
            f32 _far = 0.0f;
            u16 _width = 0u;
            u16 _height = 0u;
            u64 _last_frame = 0u;
            bool _valid = false;
        };

        struct ShadowPacket
        {
            EShadowViewType _type = EShadowViewType::kDirectional;
            u16 _target_slice = 0u;
            u16 _shadow_map_index = 0u;
            Matrix4x4f _shadow_matrix{};
            Vector3f _light_world_position = Vector3f::kZero;
            f32 _camera_near = 0.01f;
            f32 _camera_far = 1.0f;
            Vector<DrawBatch> _batches;
            bool _use_gpu = false;
            Ref<GpuStageState> _gpu_state;
            RDG::RGHandle _args_handle{};
            RDG::RGHandle _visible_handle{};
        };

        struct ViewPacket
        {
            u64 _frame = 0u;
            FoliageViewStats _stats{};
            Vector<DrawBatch> _batches;
            Vector<ShadowPacket> _shadows;
            bool _use_gpu_main = false;
            Ref<GpuStageState> _main_gpu_state;
            RDG::RGHandle _main_args_handle{};
            RDG::RGHandle _main_visible_handle{};
            bool _main_gpu_handles_ready = false;
        };

        std::array<Scope<FoliageStagePass>, 4> _passes;
        HashMap<InstanceKey, BufferCacheEntry, InstanceKeyHasher> _buffers;
        HashMap<MaterialKey, MaterialCacheEntry, MaterialKeyHasher> _materials;
        HashMap<u64, Ref<ViewPacket>> _views;
        HashMap<GpuStageKey, Ref<GpuStageState>, GpuStageKeyHasher> _gpu_states;
        HashMap<u64, FoliageHzbHistory> _hzb_history;
        u64 _current_frame = 0u;
        bool _gpu_driven_enabled = true;
        bool _hzb_enabled = true;
        AssetRef<ComputeShader> _cull_shader;
        ComputeShaderKernelId _prepare_kernel = kInvalidComputeShaderKernelId;
        ComputeShaderKernelId _cull_kernel = kInvalidComputeShaderKernelId;
        bool _cull_shader_load_attempted = false;

        void EnsureCullShader()
        {
            if (_cull_shader != nullptr || _cull_shader_load_attempted)
                return;
            _cull_shader_load_attempted = true;
            _cull_shader = AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/foliage_cull.alasset");
            const auto cs = _cull_shader.Get();
            if (cs != nullptr)
            {
                _prepare_kernel = cs->FindKernel("FoliagePrepare");
                _cull_kernel = cs->FindKernel("FoliageCull");
            }
            if (_prepare_kernel == kInvalidComputeShaderKernelId || _cull_kernel == kInvalidComputeShaderKernelId)
            {
                LOG_WARNING("FoliageRenderer: foliage_cull compute shader kernels are unavailable; using CPU chunks");
                _cull_shader = nullptr;
            }
        }

        bool IsGpuCullReady()
        {
            if (!_gpu_driven_enabled)
                return false;
            EnsureCullShader();
            const auto cs = _cull_shader.Get();
            if (cs == nullptr || !cs->IsKernelValid(_prepare_kernel) || !cs->IsKernelValid(_cull_kernel))
                return false;
            const auto ready = [&](ComputeShaderKernelId kernel)
            {
                return cs->GetKernelVariantState(kernel, cs->ActiveVariant(kernel)) == EShaderVariantState::kReady;
            };
            return ready(_prepare_kernel) && ready(_cull_kernel);
        }

        Ref<GPUBuffer> EnsureInstanceBuffer(const FoliageRenderInstance &instance, u64 frame)
        {
            if (!instance._payload || instance._payload->_instances.empty())
                return nullptr;
            const InstanceKey key{instance._scene_identity, instance._entity_identity};
            auto &entry = _buffers[key];
            entry._last_used_frame = frame;
            if (entry._instance_buffer && entry._revision == instance._payload->_revision)
                return entry._instance_buffer;

            const u32 element_count = static_cast<u32>(instance._payload->_instances.size());
            const u32 upload_bytes = element_count * static_cast<u32>(sizeof(FoliageInstanceData));
            // Reuse the existing GPU buffer when the new revision still fits its capacity. Only grow with a
            // 1.5x headroom factor so interactive brush edits do not recreate D3D12 resources every frame.
            if (entry._instance_buffer && element_count <= entry._capacity_elements)
            {
                entry._instance_buffer->SetPersistentData(reinterpret_cast<const u8 *>(instance._payload->_instances.data()), upload_bytes);
                entry._revision = instance._payload->_revision;
                return entry._instance_buffer;
            }
            const u32 grown_capacity = std::max(element_count, static_cast<u32>(std::ceil(static_cast<f32>(entry._capacity_elements) * 1.5f)));
            const u32 capacity = std::max(grown_capacity, 64u);
            BufferDesc desc{};
            desc._target = EGPUBufferTarget::kStructured;
            desc._element_size = sizeof(FoliageInstanceData);
            desc._element_num = capacity;
            desc._size = capacity * static_cast<u32>(sizeof(FoliageInstanceData));
            desc._is_readable = false;
            desc._is_random_write = false;
            desc._is_create_srv = true;
            desc._is_create_uav = false;
            auto buffer = GPUBuffer::CreateSync(desc, "Foliage/Instances");
            if (!buffer)
                return nullptr;
            buffer->SetPersistentData(reinterpret_cast<const u8 *>(instance._payload->_instances.data()), upload_bytes);
            entry._instance_buffer = buffer;
            entry._capacity_elements = capacity;
            entry._revision = instance._payload->_revision;
            return buffer;
        }

        Ref<Material> GetOrCreateFoliageMaterial(Material *source, bool point_shadow, bool indirect, u64 frame)
        {
            if (source == nullptr || source->GetActiveShader() == nullptr)
                return nullptr;
            const MaterialKey key{source->ID(), point_shadow, indirect};
            auto &entry = _materials[key];
            entry._last_used_frame = frame;
            const u32 source_ver = source->DrawStateVersion();
            const Shader *source_shader = source->GetActiveShader();
            if (!entry._derived || entry._source_draw_version != source_ver || entry._source_shader != source_shader)
            {
                auto derived = source->CreateInstance();
                if (!derived)
                    return nullptr;
                derived->EnableKeyword("FOLIAGE_INSTANCED");
                if (indirect)
                    derived->EnableKeyword("FOLIAGE_INDIRECT");
                if (point_shadow)
                    derived->EnableKeyword("CAST_POINT_SHADOW");
                entry._derived = std::move(derived);
                entry._source_draw_version = source_ver;
                entry._source_shader = source_shader;
            }
            return entry._derived;
        }

        static bool EnsureStructuredBuffer(Ref<GPUBuffer> &buffer, u32 &capacity, u32 element_size, u32 element_count,
                                           bool random_write, const String &name)
        {
            if (element_count == 0u)
                element_count = 1u;
            if (buffer && element_count <= capacity)
                return true;
            const u32 grown = std::max(element_count, std::max(16u, capacity + capacity / 2u));
            BufferDesc desc{};
            desc._target = EGPUBufferTarget::kStructured;
            desc._element_size = element_size;
            desc._element_num = grown;
            desc._size = grown * element_size;
            desc._is_readable = false;
            desc._is_random_write = random_write;
            desc._is_create_srv = true;
            desc._is_create_uav = random_write;
            auto created = GPUBuffer::CreateSync(desc, name);
            if (!created)
                return false;
            buffer = std::move(created);
            capacity = grown;
            return true;
        }

        static bool EnsureIndirectArgsBuffer(Ref<GPUBuffer> &buffer, u32 &capacity, u32 bucket_count)
        {
            if (bucket_count == 0u)
                bucket_count = 1u;
            if (buffer && bucket_count <= capacity)
                return true;
            const u32 grown = std::max(bucket_count, std::max(4u, capacity + capacity / 2u));
            BufferDesc desc{};
            // Store five uints per bucket (20-byte D3D12_DRAW_INDEXED_ARGUMENTS) as a structured uint buffer so
            // the count field is a plain atomic uint while ExecuteIndirect still reads the raw 20-byte records.
            desc._target = EGPUBufferTarget::kIndirectArguments;
            desc._element_size = sizeof(u32);
            desc._element_num = grown * 5u;
            desc._size = grown * 20u;
            desc._is_readable = false;
            desc._is_random_write = true;
            desc._is_create_srv = false;
            desc._is_create_uav = true;
            auto created = GPUBuffer::CreateSync(desc, "Foliage/GpuIndirectArgs");
            if (!created)
                return false;
            buffer = std::move(created);
            capacity = grown;
            return true;
        }

        bool EnsureStatsBuffer(GpuStageState &state)
        {
            if (state._stats != nullptr)
                return true;
            BufferDesc desc{};
            desc._target = EGPUBufferTarget::kStructured;
            desc._element_size = sizeof(u32);
            desc._element_num = sizeof(FoliageCullStats) / sizeof(u32);
            desc._size = sizeof(FoliageCullStats);
            desc._is_readable = false;
            desc._is_random_write = true;
            desc._is_create_srv = false;
            desc._is_create_uav = true;
            state._stats = GPUBuffer::CreateSync(desc, "Foliage/GpuCullStats");
            return state._stats != nullptr;
        }

        static void ReadBatchResources(RDG::RenderGraphBuilder &builder, const DrawBatch &batch, bool read_material_textures,
                                       std::unordered_set<const GpuResource *> &seen)
        {
            if (batch._instance_buffer && seen.insert(batch._instance_buffer.get()).second)
                builder.Read(builder.Import(batch._instance_buffer.get()));
            if (read_material_textures && batch._material)
            {
                for (const auto &[id, texture] : batch._material->BoundTextures())
                {
                    if (texture && seen.insert(texture.get()).second)
                        builder.Read(builder.Import(texture.get()));
                }
            }
        }

        static void ReadBucketResources(RDG::RenderGraphBuilder &builder, const Vector<GpuBucketDraw> &buckets,
                                        bool read_material_textures, std::unordered_set<const GpuResource *> &seen)
        {
            for (const auto &bucket : buckets)
            {
                if (bucket._instance_buffer && seen.insert(bucket._instance_buffer.get()).second)
                    builder.Read(builder.Import(bucket._instance_buffer.get()), EResourceUsage::kReadSRV);
                if (read_material_textures && bucket._material)
                {
                    for (const auto &[id, texture] : bucket._material->BoundTextures())
                    {
                        if (texture && seen.insert(texture.get()).second)
                            builder.Read(builder.Import(texture.get()));
                    }
                }
            }
        }

        static void DrawBatches(CommandBuffer *cmd, const Vector<DrawBatch> &batches, i32 pass_kind)
        {
            for (const auto &batch : batches)
            {
                if (!batch._mesh || !batch._material || !batch._instance_buffer || batch._instance_count == 0u)
                    continue;
                Shader *shader = batch._material->GetActiveShader();
                if (shader == nullptr)
                    continue;
                i16 pass_index = -1;
                if (pass_kind == 0)
                    pass_index = 0;
                else if (pass_kind == 1)
                    pass_index = shader->ShadowCasterPassIndex();
                else if (pass_kind == 2)
                    pass_index = shader->MotionVectorPassIndex();
                else if (pass_kind == 3)
                    pass_index = shader->FindPass("FoliageWireframe");
                if (pass_index < 0 || static_cast<u16>(pass_index) >= shader->PassCount())
                    continue;
                cmd->SetGlobalBuffer("_FoliageInstances", batch._instance_buffer.get());
                cmd->DrawMesh(batch._mesh.get(), batch._material.get(), batch._per_obj_data,
                              batch._submesh_index, static_cast<u16>(pass_index), batch._instance_count);
            }
        }

        static void DrawBatchesIndirect(CommandBuffer *cmd, const GpuStageState &state, i32 pass_kind)
        {
            if (state._batch_args == nullptr || state._visible_indices == nullptr || state._bucket_draws.empty())
                return;
            cmd->SetGlobalBuffer("_FoliageVisibleIndices", state._visible_indices.get());
            for (const auto &bucket : state._bucket_draws)
            {
                if (!bucket._mesh || !bucket._material || !bucket._instance_buffer)
                    continue;
                Shader *shader = bucket._material->GetActiveShader();
                if (shader == nullptr)
                    continue;
                i16 pass_index = -1;
                if (pass_kind == 0)
                    pass_index = 0;
                else if (pass_kind == 1)
                    pass_index = shader->ShadowCasterPassIndex();
                else if (pass_kind == 2)
                    pass_index = shader->MotionVectorPassIndex();
                else if (pass_kind == 3)
                    pass_index = shader->FindPass("FoliageWireframe");
                if (pass_index < 0 || static_cast<u16>(pass_index) >= shader->PassCount())
                    continue;
                const Ref<IndexBuffer> &ib = bucket._mesh->GetIndexBuffer(bucket._submesh_index);
                if (!ib)
                    continue;
                cmd->SetGlobalBuffer("_FoliageInstances", bucket._instance_buffer.get());
                CBufferPerObjectData per_obj = bucket._per_obj_data;
                cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerObject, &per_obj, sizeof(CBufferPerObjectData));
                cmd->DrawIndexedIndirect(bucket._mesh->GetVertexBuffer().get(), ib.get(), nullptr,
                                         bucket._material.get(), static_cast<u16>(pass_index), state._batch_args.get(),
                                         bucket._args_index * static_cast<u32>(sizeof(DrawIndexedArguments)), 1u, nullptr, 0u);
            }
        }

        Ref<GpuStageState> GetOrCreateGpuStageState(const GpuStageKey &key)
        {
            auto &entry = _gpu_states[key];
            if (!entry)
                entry = MakeRef<GpuStageState>();
            return entry;
        }

        void AddGpuCullPass(RDG::RenderGraph &graph, const String &name, const Ref<GpuStageState> &state,
                            const RDG::RGHandle &hzb_handle, RDG::RGHandle *out_args_handle,
                            RDG::RGHandle *out_visible_handle)
        {
            const RDG::RGHandle args_handle_out = *out_args_handle;
            const RDG::RGHandle visible_handle_out = *out_visible_handle;
            RDG::RGHandle produced_args{};
            RDG::RGHandle produced_visible{};
            RDG::PassDesc compute_desc;
            compute_desc._type = RDG::EPassType::kCompute;
            const bool use_hzb = state->_use_hzb && hzb_handle.IsValid();
            graph.AddPass(name, compute_desc, [state, hzb_handle, use_hzb, &produced_args, &produced_visible]
                          (RDG::RenderGraphBuilder &builder)
            {
                builder.Read(builder.Import(state->_buckets.get()), EResourceUsage::kReadSRV);
                builder.Read(builder.Import(state->_cull_items.get()), EResourceUsage::kReadSRV);
                for (const auto &component : state->_components)
                {
                    if (component._instance_buffer)
                        builder.Read(builder.Import(component._instance_buffer.get()), EResourceUsage::kReadSRV);
                }
                if (use_hzb)
                    builder.Read(hzb_handle, EResourceUsage::kReadSRV);
                produced_args = builder.Write(builder.Import(state->_batch_args.get()), EResourceUsage::kWriteUAV);
                produced_visible = builder.Write(builder.Import(state->_visible_indices.get()), EResourceUsage::kWriteUAV);
                (void)builder.Write(builder.Import(state->_stats.get()), EResourceUsage::kWriteUAV);
            }, [this, state, hzb_handle, use_hzb](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
            {
                const auto cs = _cull_shader.Get();
                if (cs == nullptr || state->_empty || state->_components.empty())
                    return;
                Texture *hzb_tex = use_hzb ? pass_graph.Resolve<Texture>(hzb_handle) : nullptr;
                const u32 total_buckets = state->_bucket_count;
                const u32 total_items = state->_item_count;
                const f32 total_candidate_instances = static_cast<f32>(state->_candidate_instances);
                cs->SetMatrix("_FoliageViewProj", state->_view_proj);
                cs->SetMatrix("_FoliagePrevViewProj", state->_prev_view_proj);
                cs->SetMatrix("_FoliageWorld", Matrix4x4f::Identity());
                cs->SetVector("_FoliageCameraPos", state->_camera_pos);
                cs->SetVector("_FoliageViewParams", state->_view_params);
                cs->SetVector("_FoliagePrevViewParams", state->_prev_view_params);
                cs->SetVector("_FoliageCullParams", state->_cull_params);
                cs->SetVector("_FoliageDispatchParams",
                              Vector4f(0.0f, static_cast<f32>(total_items), static_cast<f32>(total_buckets),
                                       static_cast<f32>(total_items)));
                cs->SetVector("_FoliageStatsParams", Vector4f(total_candidate_instances, 0.0f, 0.0f, 0.0f));
                cs->SetBuffer(_prepare_kernel, "_FoliageBuckets", state->_buckets.get());
                cs->SetBuffer(_prepare_kernel, "_FoliageBatchArgs", state->_batch_args.get());
                cs->SetBuffer(_prepare_kernel, "_FoliageCullStats", state->_stats.get());
                cmd->Dispatch(cs.get(), _prepare_kernel, 1u, 1u, 1u);
                // FoliagePrepare resets the bucket counters that FoliageCull atomically accumulates.
                // Both dispatches are recorded into the same command list, so the write-after-write hazard
                // requires an explicit UAV barrier instead of a render-graph resource transition.
                cmd->UavBarrier();

                cs->SetBuffer(_cull_kernel, "_FoliageBuckets", state->_buckets.get());
                cs->SetBuffer(_cull_kernel, "_FoliageCullItems", state->_cull_items.get());
                cs->SetBuffer(_cull_kernel, "_FoliageBatchArgs", state->_batch_args.get());
                cs->SetBuffer(_cull_kernel, "_FoliageVisibleIndices", state->_visible_indices.get());
                cs->SetBuffer(_cull_kernel, "_FoliageCullStats", state->_stats.get());
                cs->SetTexture(_cull_kernel, "_FoliageHistoryHZB",
                               hzb_tex != nullptr ? hzb_tex : Texture::s_p_default_black);
                for (const auto &component : state->_components)
                {
                    if (!component._instance_buffer || component._item_count == 0u)
                        continue;
                    cs->SetBuffer(_cull_kernel, "_FoliageInstances", component._instance_buffer.get());
                    cs->SetMatrix("_FoliageWorld", component._world);
                    cs->SetVector("_FoliageDispatchParams",
                                  Vector4f(static_cast<f32>(component._item_offset), static_cast<f32>(component._item_count),
                                           static_cast<f32>(total_buckets), static_cast<f32>(total_items)));
                    cmd->Dispatch(cs.get(), _cull_kernel, std::max(1u, component._item_count), 1u, 1u);
                    // Component dispatches share the same atomic batch arguments, stats and visible-index storage.
                    cmd->UavBarrier();
                }
            });
            *out_args_handle = produced_args;
            *out_visible_handle = produced_visible;
            (void)args_handle_out;
            (void)visible_handle_out;
        }

        void BuildGpuStageState(Ref<GpuStageState> &state, const Vector<FoliageRenderInstance> &instances,
                                u64 view_id, u32 kind, u32 index, u64 frame_index, bool shadow, bool point_shadow,
                                const Matrix4x4f &view_proj, const ViewFrustum *frustum, bool skip_frustum,
                                const Vector3f &camera_pos, f32 viewport_width, f32 viewport_height, f32 proj_scale_y,
                                u32 target_layer_mask, bool use_hzb, const Matrix4x4f &prev_view_proj,
                                const Vector4f &prev_view_params)
        {
            state->_last_used_frame = frame_index;
            state->_components.clear();
            state->_bucket_draws.clear();
            state->_item_count = 0u;
            state->_bucket_count = 0u;
            state->_candidate_instances = 0u;
            state->_use_hzb = use_hzb;
            state->_empty = true;
            state->_view_proj = view_proj;
            state->_prev_view_proj = prev_view_proj;
            state->_camera_pos = Vector4f(camera_pos.x, camera_pos.y, camera_pos.z, 1.0f);
            state->_view_params = Vector4f(viewport_width, viewport_height, 1.0f, proj_scale_y);
            state->_prev_view_params = prev_view_params;
            state->_cull_params = Vector4f(use_hzb ? 1.0f : 0.0f, shadow ? 1.0f : 0.0f, 0.002f, 0.0f);

            Vector<FoliageCullItem> items;
            Vector<FoliageGpuBucketDesc> bucket_descs;
            Vector<GpuComponentDispatch> components;
            Vector<GpuBucketDraw> bucket_draws;
            u64 visible_need = 0u;
            u64 candidate_total = 0u;
            bool build_valid = true;

            for (const auto &instance : instances)
            {
                if (!instance._visible || !instance._payload || (instance._layer_mask & target_layer_mask) == 0u)
                    continue;
                if (shadow && !instance._cast_shadow)
                    continue;
                const auto buf_it = _buffers.find({instance._scene_identity, instance._entity_identity});
                if (buf_it == _buffers.end() || !buf_it->second._instance_buffer)
                    continue;
                const Ref<GPUBuffer> &inst_buf = buf_it->second._instance_buffer;
                const Vector4f wind_override = MakeFoliageWindOverride(instance);
                const u32 component_first_item = static_cast<u32>(items.size());

                if (instance._layers.empty())
                    continue;
                for (u32 layer_index = 0u; layer_index < instance._layers.size(); ++layer_index)
                {
                    const auto &layer = instance._layers[layer_index];
                    if (shadow && !layer._cast_shadow)
                        continue;
                    if (layer._lods.empty())
                        continue;
                    Vector<const FoliageRenderLod *> valid_lods;
                    valid_lods.reserve(shadow ? 1u : layer._lods.size());
                    if (shadow)
                    {
                        const auto &lod = layer._lods.front();
                        if (!FoliageLodUsable(lod) || !lod._cast_shadow)
                            continue;
                        valid_lods.push_back(&lod);
                    }
                    else
                    {
                        if (!FoliageLodUsable(layer._lods.front()))
                            continue;
                        for (const auto &lod : layer._lods)
                        {
                            if (FoliageLodUsable(lod))
                                valid_lods.push_back(&lod);
                        }
                    }
                    if (valid_lods.empty())
                        continue;
                    const f32 cull_distance = shadow ? layer._shadow_cull_distance : layer._cull_distance;

                    Vector<const FoliageChunkData *> candidate_chunks;
                    Vector<u32> candidate_counts;
                    u64 layer_candidate_instances = 0u;
                    for (const auto &chunk : instance._payload->_chunks)
                    {
                        if (chunk._layer_index != layer_index || chunk._instance_count == 0u)
                            continue;
                        const u32 effective_count = std::clamp(
                            static_cast<u32>(std::round(static_cast<f32>(chunk._instance_count) * instance._density_scale)),
                            0u, chunk._instance_count);
                        if (effective_count == 0u)
                            continue;
                        const AABB world_bounds = chunk._local_bounds * instance._world_matrix;
                        if (cull_distance > 0.0f &&
                            DistanceSqPointToAABB(camera_pos, world_bounds) > cull_distance * cull_distance)
                            continue;
                        if (!skip_frustum && frustum != nullptr && !ViewFrustum::Conatin(*frustum, world_bounds))
                            continue;
                        candidate_chunks.push_back(&chunk);
                        candidate_counts.push_back(effective_count);
                        layer_candidate_instances += effective_count;
                    }
                    if (candidate_chunks.empty() || layer_candidate_instances == 0u)
                        continue;

                    AABB local_union = FoliageLodLocalBounds(*valid_lods.front());
                    for (u32 lod_index = 1u; lod_index < valid_lods.size(); ++lod_index)
                    {
                        const AABB lod_bounds = FoliageLodLocalBounds(*valid_lods[lod_index]);
                        local_union._min = Math::Min(local_union._min, lod_bounds._min);
                        local_union._max = Math::Max(local_union._max, lod_bounds._max);
                    }
                    const Vector3f local_center = local_union.Center();
                    const Vector3f local_half = local_union.Size() * 0.5f;
                    const f32 local_radius = std::max(
                        std::sqrt(local_half.x * local_half.x + local_half.y * local_half.y + local_half.z * local_half.z),
                        0.25f);

                    const u32 bucket_base = static_cast<u32>(bucket_descs.size());
                    Vector<Ref<Material>> derived_materials;
                    derived_materials.reserve(valid_lods.size());
                    bool materials_ok = true;
                    for (const FoliageRenderLod *lod : valid_lods)
                    {
                        auto derived = GetOrCreateFoliageMaterial(lod->_material.get(), point_shadow, true, frame_index);
                        if (!derived)
                        {
                            materials_ok = false;
                            break;
                        }
                        derived_materials.push_back(std::move(derived));
                    }
                    if (!materials_ok)
                        continue;
                    const u64 layer_visible_capacity = layer_candidate_instances;
                    if (visible_need + layer_visible_capacity * valid_lods.size() > std::numeric_limits<u32>::max() ||
                        candidate_total + layer_candidate_instances > std::numeric_limits<u32>::max())
                    {
                        LOG_WARNING("FoliageRenderer: GPU cull capacity overflow, skipping remaining layers this frame");
                        build_valid = false;
                        break;
                    }
                    for (u32 lod_slot = 0u; lod_slot < valid_lods.size(); ++lod_slot)
                    {
                        const FoliageRenderLod &lod = *valid_lods[lod_slot];
                        const u32 args_index = static_cast<u32>(bucket_descs.size());
                        FoliageGpuBucketDesc bucket{};
                        bucket._args_index = args_index;
                        bucket._visible_offset = static_cast<u32>(visible_need);
                        bucket._lod_index = lod_slot;
                        bucket._index_count = static_cast<u32>(lod._mesh->GetIndicesCount(lod._submesh_index));
                        bucket._base_vertex_location = 0;
                        bucket._start_index_location = 0u;
                        bucket._screen_transition = lod._screen_relative_transition;
                        bucket._max_distance = lod._max_distance;
                        bucket_descs.push_back(bucket);

                        GpuBucketDraw draw{};
                        draw._mesh = lod._mesh;
                        draw._material = derived_materials[lod_slot];
                        draw._instance_buffer = inst_buf;
                        draw._submesh_index = lod._submesh_index;
                        draw._lod_index = lod_slot;
                        draw._visible_offset = bucket._visible_offset;
                        draw._args_index = args_index;
                        draw._per_obj_data._MatrixWorld = instance._world_matrix;
                        draw._per_obj_data._MatrixInvWorld = MatrixInverse(instance._world_matrix);
                        draw._per_obj_data._MatrixWorld_Pre = instance._prev_world_matrix;
                        draw._per_obj_data._ObjectID = bucket._visible_offset;
                        draw._per_obj_data._SubmeshID = lod._submesh_index;
                        draw._per_obj_data._FoliageWindOverride = wind_override;
                        draw._per_obj_data._MotionVectorParam = shadow
                            ? Vector4f(0.0f, 0.0f, 0.0f, 0.0f)
                            : Vector4f(0.0f, 0.0f, layer._cull_distance, layer._fade_range);
                        bucket_draws.push_back(std::move(draw));
                        visible_need += layer_visible_capacity;
                    }
                    const u32 lod_count = static_cast<u32>(valid_lods.size());
                    for (u32 chunk_slot = 0u; chunk_slot < candidate_chunks.size(); ++chunk_slot)
                    {
                        FoliageCullItem item{};
                        item._instance_offset = candidate_chunks[chunk_slot]->_instance_offset;
                        item._instance_count = candidate_counts[chunk_slot];
                        item._first_bucket = bucket_base;
                        item._lod_count = lod_count;
                        item._cull_distance = cull_distance;
                        item._fade_range = layer._fade_range;
                        item._flags = shadow ? 1u : 0u;
                        item._local_bounds_center_radius = Vector4f(local_center.x, local_center.y, local_center.z, local_radius);
                        items.push_back(item);
                    }
                    candidate_total += layer_candidate_instances;
                }
                if (!build_valid)
                    break;
                const u32 component_item_count = static_cast<u32>(items.size()) - component_first_item;
                if (component_item_count > 0u)
                {
                    GpuComponentDispatch component{};
                    component._instance_buffer = inst_buf;
                    component._world = instance._world_matrix;
                    component._item_offset = component_first_item;
                    component._item_count = component_item_count;
                    components.push_back(std::move(component));
                }
            }
            if (!build_valid)
            {
                items.clear();
                bucket_descs.clear();
                bucket_draws.clear();
                components.clear();
                visible_need = 0u;
                candidate_total = 0u;
            }

            state->_item_count = static_cast<u32>(items.size());
            state->_bucket_count = static_cast<u32>(bucket_descs.size());
            state->_candidate_instances = static_cast<u32>(candidate_total);
            state->_components = std::move(components);
            state->_bucket_draws = std::move(bucket_draws);
            state->_empty = state->_bucket_count == 0u || state->_item_count == 0u;
            if (state->_empty)
            {
                state->_components.clear();
                state->_bucket_draws.clear();
                return;
            }
            if (!EnsureStructuredBuffer(state->_cull_items, state->_item_capacity, sizeof(FoliageCullItem),
                                        state->_item_count, false, "Foliage/GpuCullItems") ||
                !EnsureStructuredBuffer(state->_buckets, state->_bucket_capacity, sizeof(FoliageGpuBucketDesc),
                                        state->_bucket_count, false, "Foliage/GpuBuckets") ||
                !EnsureIndirectArgsBuffer(state->_batch_args, state->_args_capacity, state->_bucket_count) ||
                !EnsureStructuredBuffer(state->_visible_indices, state->_visible_capacity, sizeof(u32),
                                        static_cast<u32>(visible_need), true, "Foliage/GpuVisibleIndices") ||
                !EnsureStatsBuffer(*state))
            {
                LOG_WARNING("FoliageRenderer: failed to allocate GPU-driven state buffers; falling back to CPU chunks");
                state->_components.clear();
                state->_bucket_draws.clear();
                state->_empty = true;
                return;
            }
            state->_cull_items->SetData(reinterpret_cast<const u8 *>(items.data()),
                                        static_cast<u32>(items.size() * sizeof(FoliageCullItem)));
            state->_buckets->SetData(reinterpret_cast<const u8 *>(bucket_descs.data()),
                                     static_cast<u32>(bucket_descs.size() * sizeof(FoliageGpuBucketDesc)));
        }

        void RecordCullPass(RDG::RenderGraph &graph, const String &name, const RDG::RGHandle &hzb_handle,
                            const Ref<GpuStageState> &state, RDG::RGHandle &args_handle, RDG::RGHandle &visible_handle)
        {
            AddGpuCullPass(graph, name, state, hzb_handle, &args_handle, &visible_handle);
        }
    };

    FoliageRenderer::FoliageRenderer() : RenderFeature("Foliage"), _impl(MakeScope<Impl>())
    {
        _impl->_passes[kShadowStage] = MakeScope<FoliageStagePass>(*this, kShadowStage, "FoliageShadows", 82u);
        _impl->_passes[kGeometryStage] = MakeScope<FoliageStagePass>(*this, kGeometryStage, "FoliageGBuffer", 182u);
        _impl->_passes[kMotionStage] = MakeScope<FoliageStagePass>(*this, kMotionStage, "FoliageMotion", 452u);
        _impl->_passes[kWireframeStage] = MakeScope<FoliageStagePass>(*this, kWireframeStage, "FoliageWireframe", 602u);
    }

    FoliageRenderer::~FoliageRenderer() = default;

    bool FoliageRenderer::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._is_lit && !view_config._is_debug_voxel && view_config._path != ERenderPath::kPathTracing;
    }

    void FoliageRenderer::SetGpuDrivenEnabled(bool enabled)
    {
        _impl->_gpu_driven_enabled = enabled;
    }

    bool FoliageRenderer::IsGpuDrivenEnabled() const
    {
        return _impl->_gpu_driven_enabled;
    }

    void FoliageRenderer::SetHistoryHzbEnabled(bool enabled)
    {
        _impl->_hzb_enabled = enabled;
    }

    bool FoliageRenderer::IsHistoryHzbEnabled() const
    {
        return _impl->_hzb_enabled;
    }

    void FoliageRenderer::PrepareResources(const SceneRenderData &scene, u64 frame_index)
    {
        _impl->_current_frame = frame_index;
        _impl->EnsureCullShader();
        if (scene._foliages != nullptr)
        {
            for (const auto &instance : *scene._foliages)
            {
                _impl->EnsureInstanceBuffer(instance, frame_index);
                for (const auto &layer : instance._layers)
                {
                    for (const auto &lod : layer._lods)
                    {
                        if (lod._material)
                            _impl->GetOrCreateFoliageMaterial(lod._material.get(), false, false, frame_index);
                    }
                }
            }
        }
        for (auto it = _impl->_buffers.begin(); it != _impl->_buffers.end();)
        {
            if (frame_index > it->second._last_used_frame + 120u)
                it = _impl->_buffers.erase(it);
            else
                ++it;
        }
        for (auto it = _impl->_materials.begin(); it != _impl->_materials.end();)
        {
            if (frame_index > it->second._last_used_frame + 120u)
                it = _impl->_materials.erase(it);
            else
                ++it;
        }
        for (auto it = _impl->_views.begin(); it != _impl->_views.end();)
        {
            if (frame_index > it->second->_frame + 3u)
                it = _impl->_views.erase(it);
            else
                ++it;
        }
        for (auto it = _impl->_gpu_states.begin(); it != _impl->_gpu_states.end();)
        {
            if (frame_index > it->second->_last_used_frame + 120u)
                it = _impl->_gpu_states.erase(it);
            else
                ++it;
        }
        for (auto it = _impl->_hzb_history.begin(); it != _impl->_hzb_history.end();)
        {
            if (it->second._valid && it->second._last_frame + 1u < frame_index && frame_index > it->second._last_frame + 120u)
                it = _impl->_hzb_history.erase(it);
            else
                ++it;
        }
    }

    void FoliageRenderer::PrepareView(RenderPassContext &data)
    {
        data._view._foliage_renderer = this;
        auto packet = MakeRef<Impl::ViewPacket>();
        packet->_frame = data._frame._frame_index;
        _impl->_views[data._view._view_id] = packet;

        if (!data._scene_data._foliages || !data._view._camera || !IsActive() || !SupportsView(data._view._config))
            return;

        const Camera *camera = data._view._camera;
        const Vector3f cam_pos = camera->Position();
        const ViewFrustum &cam_frustum = camera->GetViewFrustum();
        const u32 cam_layer_mask = camera->_layer_mask;
        const bool skip_frustum = camera->IsCustomVP();
        const u32 shadow_layer_mask = g_engine_config.ShadowCaster;
        const u64 frame_index = data._frame._frame_index;

        for (const auto &instance : *data._scene_data._foliages)
        {
            if (!instance._visible || !instance._payload || (instance._layer_mask & cam_layer_mask) == 0u)
                continue;
            const auto buf_it = _impl->_buffers.find({instance._scene_identity, instance._entity_identity});
            if (buf_it == _impl->_buffers.end() || !buf_it->second._instance_buffer)
                continue;
            const Ref<GPUBuffer> &inst_buf = buf_it->second._instance_buffer;
            const Vector4f wind_override = MakeFoliageWindOverride(instance);
            const auto &chunks = instance._payload->_chunks;
            packet->_stats._total_chunks += static_cast<u32>(chunks.size());

            for (const auto &chunk : chunks)
            {
                if (chunk._layer_index >= instance._layers.size() || chunk._instance_count == 0u)
                    continue;
                const auto &layer = instance._layers[chunk._layer_index];
                if (!layer._mesh || !layer._material || layer._submesh_index >= layer._mesh->SubmeshCount())
                    continue;
                const u32 effective_count = std::clamp(
                    static_cast<u32>(std::round(static_cast<f32>(chunk._instance_count) * instance._density_scale)),
                    0u, chunk._instance_count);
                if (effective_count == 0u)
                    continue;

                const AABB world_bounds = chunk._local_bounds * instance._world_matrix;
                const bool distance_visible = !(layer._cull_distance > 0.0f &&
                    DistanceSqPointToAABB(cam_pos, world_bounds) > layer._cull_distance * layer._cull_distance);
                const bool frustum_visible = skip_frustum || ViewFrustum::Conatin(cam_frustum, world_bounds);
                if (!distance_visible)
                    continue;
                if (!frustum_visible)
                    continue;

                auto derived_mat = _impl->GetOrCreateFoliageMaterial(layer._material.get(), false, false, packet->_frame);
                if (!derived_mat)
                    continue;

                Impl::DrawBatch batch{};
                batch._mesh = layer._mesh;
                batch._material = std::move(derived_mat);
                batch._instance_buffer = inst_buf;
                batch._submesh_index = layer._submesh_index;
                batch._instance_count = effective_count;
                batch._per_obj_data._MatrixWorld = instance._world_matrix;
                batch._per_obj_data._MatrixInvWorld = MatrixInverse(instance._world_matrix);
                batch._per_obj_data._MatrixWorld_Pre = instance._prev_world_matrix;
                batch._per_obj_data._ObjectID = chunk._instance_offset;
                batch._per_obj_data._SubmeshID = layer._submesh_index;
                batch._per_obj_data._FoliageWindOverride = wind_override;
                batch._per_obj_data._MotionVectorParam = Vector4f(
                    0.0f, 0.0f, layer._cull_distance, layer._fade_range);
                packet->_batches.push_back(std::move(batch));
                ++packet->_stats._visible_chunks;
                packet->_stats._visible_instances += effective_count;
            }
        }

        // M3 GPU-driven cull state: CPU coarse chunk culling above still bounds the work; the compute pass then
        // refines per-instance frustum/distance/history-HZB visibility, selects LODs and fills indirect arguments.
        if (_impl->IsGpuCullReady())
        {
            const Matrix4x4f current_vp = camera->GetViewProjJittered();
            const u32 view_w = data._view._width;
            const u32 view_h = data._view._height;
            const Matrix4x4f projection = camera->GetProj();
            const f32 proj_scale_y = ProjectionScaleY(projection);
            auto &history = _impl->_hzb_history[data._view._view_id];
            const Vector3f camera_delta = camera->Position() - history._position;
            const bool hzb_history_continuous = history._valid && history._last_frame + 1u == frame_index &&
                history._width == view_w && history._height == view_h &&
                std::abs(history._vertical_fov_degrees - camera->VerticalFov()) < 1.0e-3f &&
                std::abs(history._aspect - camera->Aspect()) < 1.0e-4f &&
                std::abs(history._near - camera->Near()) < 1.0e-4f &&
                std::abs(history._far - camera->Far()) < 1.0e-3f &&
                Math::DotProduct(camera_delta, camera_delta) < 4.0f &&
                Math::DotProduct(camera->Forward(), history._forward) > 0.966f &&
                Math::DotProduct(camera->Up(), history._up) > 0.966f;
            const bool use_hzb = _impl->_hzb_enabled && data._view._hzb_history_valid && hzb_history_continuous;
            Vector4f prev_view_params(0.0f, 0.0f, 0.0f, 0.0f);
            if (hzb_history_continuous && history._width > 0u && history._height > 0u)
            {
                const u16 half_w = static_cast<u16>((history._width + 1u) >> 1u);
                const u16 half_h = static_cast<u16>((history._height + 1u) >> 1u);
                const u16 mip_count = std::min<u16>(Texture::MaxMipmapCount(half_w, half_h), 8u);
                prev_view_params = Vector4f(static_cast<f32>(half_w), static_cast<f32>(half_h),
                                            static_cast<f32>(mip_count), 0.0f);
            }
            const Impl::GpuStageKey main_key{data._view._view_id, 0u, 0u};
            Ref<Impl::GpuStageState> main_state = _impl->GetOrCreateGpuStageState(main_key);
            _impl->BuildGpuStageState(main_state, *data._scene_data._foliages, data._view._view_id, 0u, 0u,
                                      frame_index, false, false, current_vp, &cam_frustum, skip_frustum, cam_pos,
                                      static_cast<f32>(view_w), static_cast<f32>(view_h), proj_scale_y,
                                      cam_layer_mask, use_hzb, history._view_proj, prev_view_params);
            packet->_use_gpu_main = true;
            packet->_main_gpu_state = main_state;
            packet->_stats._gpu_driven = true;
            packet->_stats._indirect_buckets = main_state->_bucket_count;

            history._view_proj = current_vp;
            history._position = cam_pos;
            history._forward = camera->Forward();
            history._up = camera->Up();
            history._vertical_fov_degrees = camera->VerticalFov();
            history._aspect = camera->Aspect();
            history._near = camera->Near();
            history._far = camera->Far();
            history._width = static_cast<u16>(view_w);
            history._height = static_cast<u16>(view_h);
            history._last_frame = frame_index;
            history._valid = true;
        }

        if (!data._view._render_shadow_maps || !data._view._shadow_set)
            return;

        u32 shadow_index = 0u;
        for (const auto &shadow_view : data._view._shadow_set->_views)
        {
            Impl::ShadowPacket shadow_packet{};
            shadow_packet._type = shadow_view._type;
            shadow_packet._target_slice = shadow_view._target_slice;
            shadow_packet._shadow_map_index = shadow_view._shadow_map_index;
            shadow_packet._shadow_matrix = shadow_view._shadow_matrix;
            shadow_packet._light_world_position = shadow_view._light_world_position;
            shadow_packet._camera_near = shadow_view._camera_near;
            shadow_packet._camera_far = shadow_view._camera_far;

            const ViewFrustum &shadow_frustum = shadow_view._camera.GetViewFrustum();
            const bool is_point = shadow_view._type == EShadowViewType::kPoint;

            for (const auto &instance : *data._scene_data._foliages)
            {
                if (!instance._visible || !instance._cast_shadow || !instance._payload ||
                    (instance._layer_mask & shadow_layer_mask) == 0u)
                    continue;
                const auto buf_it = _impl->_buffers.find({instance._scene_identity, instance._entity_identity});
                if (buf_it == _impl->_buffers.end() || !buf_it->second._instance_buffer)
                    continue;
                const Ref<GPUBuffer> &inst_buf = buf_it->second._instance_buffer;
                const Vector4f wind_override = MakeFoliageWindOverride(instance);

                for (const auto &chunk : instance._payload->_chunks)
                {
                    if (chunk._layer_index >= instance._layers.size() || chunk._instance_count == 0u)
                        continue;
                    const auto &layer = instance._layers[chunk._layer_index];
                    if (!layer._cast_shadow || !layer._mesh || !layer._material ||
                        layer._submesh_index >= layer._mesh->SubmeshCount())
                        continue;
                    const u32 effective_count = std::clamp(
                        static_cast<u32>(std::round(static_cast<f32>(chunk._instance_count) * instance._density_scale)),
                        0u, chunk._instance_count);
                    if (effective_count == 0u)
                        continue;

                    const AABB world_bounds = chunk._local_bounds * instance._world_matrix;
                    if (layer._shadow_cull_distance > 0.0f &&
                        DistanceSqPointToAABB(cam_pos, world_bounds) > layer._shadow_cull_distance * layer._shadow_cull_distance)
                        continue;
                    if (!ViewFrustum::Conatin(shadow_frustum, world_bounds))
                        continue;

                    auto derived_mat = _impl->GetOrCreateFoliageMaterial(layer._material.get(), is_point, false, packet->_frame);
                    if (!derived_mat)
                        continue;

                    Impl::DrawBatch batch{};
                    batch._mesh = layer._mesh;
                    batch._material = std::move(derived_mat);
                    batch._instance_buffer = inst_buf;
                    batch._submesh_index = layer._submesh_index;
                    batch._instance_count = effective_count;
                    batch._per_obj_data._MatrixWorld = instance._world_matrix;
                    batch._per_obj_data._MatrixInvWorld = MatrixInverse(instance._world_matrix);
                    batch._per_obj_data._MatrixWorld_Pre = instance._prev_world_matrix;
                    batch._per_obj_data._ObjectID = chunk._instance_offset;
                    batch._per_obj_data._SubmeshID = layer._submesh_index;
                    batch._per_obj_data._FoliageWindOverride = wind_override;
                    // Shadow pass disables camera-based distance fade (already chunk-culled by shadow_cull_distance).
                    batch._per_obj_data._MotionVectorParam = Vector4f(0.0f, 0.0f, 0.0f, 0.0f);
                    shadow_packet._batches.push_back(std::move(batch));
                    ++packet->_stats._shadow_chunks;
                    packet->_stats._shadow_instances += effective_count;
                }
            }
            if (_impl->IsGpuCullReady())
            {
                const Impl::GpuStageKey shadow_key{data._view._view_id, 1u, shadow_index};
                Ref<Impl::GpuStageState> shadow_state = _impl->GetOrCreateGpuStageState(shadow_key);
                _impl->BuildGpuStageState(shadow_state, *data._scene_data._foliages, data._view._view_id, 1u, shadow_index,
                                          frame_index, true, is_point, shadow_view._shadow_matrix, &shadow_frustum, false,
                                          cam_pos, static_cast<f32>(data._view._width), static_cast<f32>(data._view._height),
                                          0.0f, shadow_layer_mask, false, Matrix4x4f::Identity(),
                                          Vector4f(0.0f, 0.0f, 0.0f, 0.0f));
                shadow_packet._use_gpu = true;
                shadow_packet._gpu_state = shadow_state;
            }
            ++shadow_index;
            if (!shadow_packet._batches.empty() || (shadow_packet._use_gpu && shadow_packet._gpu_state && !shadow_packet._gpu_state->_empty))
                packet->_shadows.push_back(std::move(shadow_packet));
        }
    }

    void FoliageRenderer::AddRenderPasses(Renderer &renderer, const RenderPassContext &, const ResolvedRenderViewConfig &config)
    {
        renderer.EnqueuePass(_impl->_passes[kShadowStage].get());
        renderer.EnqueuePass(_impl->_passes[kGeometryStage].get());
        if (config._purpose == ERenderPurpose::kCamera)
            renderer.EnqueuePass(_impl->_passes[kMotionStage].get());
        if (config._is_wireframe)
            renderer.EnqueuePass(_impl->_passes[kWireframeStage].get());
    }

    FoliageViewStats FoliageRenderer::GetViewStats(u64 view_id) const
    {
        const auto found = _impl->_views.find(view_id);
        return found != _impl->_views.end() ? found->second->_stats : FoliageViewStats{};
    }

    bool FoliageRenderer::ReadBackViewGpuStats(u64 view_id, FoliageViewGpuCullStats &out_stats,
                                               Vector<FoliageGpuBucketReadback> *out_buckets)
    {
        out_stats = {};
        if (out_buckets != nullptr)
            out_buckets->clear();
        const Impl::GpuStageKey key{view_id, 0u, 0u};
        const auto found = _impl->_gpu_states.find(key);
        if (found == _impl->_gpu_states.end() || found->second->_empty || found->second->_stats == nullptr ||
            found->second->_batch_args == nullptr)
            return false;
        const Ref<Impl::GpuStageState> &state = found->second;
        FoliageCullStats raw_stats{};
        GraphicsContext::Get().ReadBack(state->_stats.get(), reinterpret_cast<u8 *>(&raw_stats), sizeof(raw_stats));
        out_stats._input_instances = raw_stats._input_instances;
        out_stats._frustum_culled = raw_stats._frustum_culled;
        out_stats._distance_culled = raw_stats._distance_culled;
        out_stats._hzb_culled = raw_stats._hzb_culled;
        out_stats._visible_instances = raw_stats._visible_instances;
        out_stats._bucket_count = raw_stats._bucket_count;
        out_stats._item_count = raw_stats._item_count;
        out_stats._reserved = raw_stats._reserved;
        if (out_buckets != nullptr && state->_bucket_count > 0u)
        {
            Vector<DrawIndexedArguments> args(state->_bucket_count);
            GraphicsContext::Get().ReadBack(state->_batch_args.get(), reinterpret_cast<u8 *>(args.data()),
                                           static_cast<u32>(args.size() * sizeof(DrawIndexedArguments)));
            out_buckets->reserve(state->_bucket_draws.size());
            for (u32 index = 0u; index < state->_bucket_draws.size() && index < args.size(); ++index)
            {
                const auto &draw = state->_bucket_draws[index];
                const auto &arg = args[draw._args_index];
                FoliageGpuBucketReadback bucket{};
                bucket._lod_index = draw._lod_index;
                bucket._visible_offset = draw._visible_offset;
                bucket._args_index = draw._args_index;
                bucket._index_count = arg._index_count_per_instance;
                bucket._instance_count = arg._instance_count;
                bucket._start_index = arg._start_index_location;
                bucket._base_vertex = arg._base_vertex_location;
                bucket._start_instance = arg._start_instance_location;
                out_buckets->push_back(bucket);
            }
        }
        return true;
    }

    void FoliageRenderer::RecordStage(u32 stage, RDG::RenderGraph &graph, RenderPassContext &data)
    {
        const auto found = _impl->_views.find(data._view._view_id);
        if (found == _impl->_views.end())
            return;
        const auto packet = found->second;

        if (stage == kShadowStage)
        {
            for (auto &shadow : packet->_shadows)
            {
                const bool use_gpu = shadow._use_gpu && shadow._gpu_state && !shadow._gpu_state->_empty;
                if (!use_gpu && shadow._batches.empty())
                    continue;
                const auto original = shadow._type == EShadowViewType::kDirectional
                    ? data._rg_handles._main_light_shadow_map
                    : (shadow._type == EShadowViewType::kPoint ? data._rg_handles._point_light_shadow_maps
                                                               : data._rg_handles._addi_shadow_maps);
                if (use_gpu)
                {
                    _impl->RecordCullPass(graph, "FoliageCullShadow", data._rg_handles._hzb, shadow._gpu_state,
                                          shadow._args_handle, shadow._visible_handle);
                }
                auto target = std::make_shared<RDG::RGHandle>(original);
                const RDG::RGHandle args_handle = shadow._args_handle;
                const RDG::RGHandle visible_handle = shadow._visible_handle;
                graph.AddPass("FoliageShadows", {}, [packet, shadow, target, args_handle, visible_handle, use_gpu](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(*target, EResourceUsage::kDSV);
                    *target = builder.Write(*target, EResourceUsage::kDSV);
                    if (use_gpu)
                    {
                        builder.Read(args_handle, EResourceUsage::kIndirectArgument);
                        builder.Read(visible_handle, EResourceUsage::kReadSRV);
                    }
                    std::unordered_set<const GpuResource *> seen;
                    if (use_gpu)
                        Impl::ReadBucketResources(builder, shadow._gpu_state->_bucket_draws, true, seen);
                    else
                    {
                        for (const auto &batch : shadow._batches)
                            Impl::ReadBatchResources(builder, batch, true, seen);
                    }
                }, [shadow, target, use_gpu](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &ctx)
                {
                    auto *texture = pass_graph.Resolve<RenderTexture>(*target);
                    if (texture == nullptr)
                        return;
                    const bool is_point = shadow._type == EShadowViewType::kPoint;
                    const u16 slice = is_point
                        ? texture->CalculateViewIndex(Texture::ETextureViewType::kDSV,
                                                      static_cast<ECubemapFace>(shadow._target_slice + 1u),
                                                      0u, shadow._shadow_map_index)
                        : texture->CalculateViewIndex(Texture::ETextureViewType::kDSV, 0u, shadow._target_slice);
                    cmd->SetRenderTargetLoadAction(texture, ELoadStoreAction::kLoad);
                    cmd->SetRenderTarget(nullptr, texture, 0u, slice);

                    CBufferPerCameraData camera_data{};
                    camera_data._MatrixVP = shadow._shadow_matrix;
                    camera_data._CameraPos = Vector4f(shadow._light_world_position, 0.0f);
                    camera_data._ZBufferParams.z = shadow._type == EShadowViewType::kDirectional ? 1.0f : 0.0f;
                    if (is_point)
                        camera_data._ZBufferParams = Vector4f(shadow._camera_near, shadow._camera_far, 0.0f, 0.0f);
                    cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, &camera_data, sizeof(CBufferPerCameraData));

                    if (use_gpu)
                        Impl::DrawBatchesIndirect(cmd, *shadow._gpu_state, 1);
                    else
                        Impl::DrawBatches(cmd, shadow._batches, 1);

                    if (ctx._view._p_per_camera_cbuf != nullptr)
                        cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, ctx._view._p_per_camera_cbuf);
                });
                if (shadow._type == EShadowViewType::kDirectional)
                    data._rg_handles._main_light_shadow_map = *target;
                else if (shadow._type == EShadowViewType::kPoint)
                    data._rg_handles._point_light_shadow_maps = *target;
                else
                    data._rg_handles._addi_shadow_maps = *target;
            }
            return;
        }

        if (stage == kGeometryStage)
        {
            if (!packet->_use_gpu_main && packet->_batches.empty())
                return;
            if (packet->_use_gpu_main)
            {
                if (!packet->_main_gpu_state || packet->_main_gpu_state->_empty)
                    return;
                _impl->RecordCullPass(graph, "FoliageCullMain", data._rg_handles._hzb,
                                      packet->_main_gpu_state, packet->_main_args_handle,
                                      packet->_main_visible_handle);
                packet->_main_gpu_handles_ready = true;
            }
            const auto state = packet->_main_gpu_state;
            const RDG::RGHandle args_handle = packet->_main_args_handle;
            const RDG::RGHandle visible_handle = packet->_main_visible_handle;
            const bool use_gpu = packet->_use_gpu_main;
            graph.AddPass("FoliageGBuffer", {}, [packet, state, args_handle, visible_handle, use_gpu, &data](RDG::RenderGraphBuilder &builder)
            {
                for (auto &target : data._rg_handles._gbuffers)
                {
                    builder.Read(target, EResourceUsage::kWriteRTV);
                    target = builder.Write(target);
                }
                builder.Read(data._rg_handles._surface_primitive, EResourceUsage::kWriteRTV);
                data._rg_handles._surface_primitive = builder.Write(data._rg_handles._surface_primitive);
                builder.Read(data._rg_handles._depth_target, EResourceUsage::kDSV);
                data._rg_handles._depth_target = builder.Write(data._rg_handles._depth_target, EResourceUsage::kDSV);
                if (data._rg_handles._environment_sh.IsValid())
                    builder.Read(data._rg_handles._environment_sh);
                if (use_gpu)
                {
                    builder.Read(args_handle, EResourceUsage::kIndirectArgument);
                    builder.Read(visible_handle, EResourceUsage::kReadSRV);
                }
                std::unordered_set<const GpuResource *> seen;
                if (use_gpu)
                    Impl::ReadBucketResources(builder, state->_bucket_draws, true, seen);
                else
                {
                    for (const auto &batch : packet->_batches)
                        Impl::ReadBatchResources(builder, batch, true, seen);
                }
            }, [packet, state, use_gpu](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &ctx)
            {
                auto targets = ctx._rg_handles._gbuffers;
                targets.push_back(ctx._rg_handles._surface_primitive);
                for (const auto target : targets)
                    cmd->SetRenderTargetLoadAction(target, ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(ctx._rg_handles._depth_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTargets(targets, ctx._rg_handles._depth_target);
                if (use_gpu)
                    Impl::DrawBatchesIndirect(cmd, *state, 0);
                else
                    Impl::DrawBatches(cmd, packet->_batches, 0);
            });
        }
        else if (stage == kMotionStage)
        {
            if (!packet->_use_gpu_main && packet->_batches.empty())
                return;
            if (packet->_use_gpu_main && (!packet->_main_gpu_state || packet->_main_gpu_state->_empty))
                return;
            if (packet->_use_gpu_main && !packet->_main_gpu_handles_ready)
                return;
            const auto state = packet->_main_gpu_state;
            const RDG::RGHandle args_handle = packet->_main_args_handle;
            const RDG::RGHandle visible_handle = packet->_main_visible_handle;
            const bool use_gpu = packet->_use_gpu_main;
            graph.AddPass("FoliageMotion", {}, [packet, state, args_handle, visible_handle, use_gpu, &data](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(data._rg_handles._motion_vector_tex, EResourceUsage::kWriteRTV);
                data._rg_handles._motion_vector_tex = builder.Write(data._rg_handles._motion_vector_tex);
                builder.Read(data._rg_handles._depth_target, EResourceUsage::kDSV);
                if (use_gpu)
                {
                    builder.Read(args_handle, EResourceUsage::kIndirectArgument);
                    builder.Read(visible_handle, EResourceUsage::kReadSRV);
                }
                std::unordered_set<const GpuResource *> seen;
                if (use_gpu)
                    Impl::ReadBucketResources(builder, state->_bucket_draws, true, seen);
                else
                {
                    for (const auto &batch : packet->_batches)
                        Impl::ReadBatchResources(builder, batch, true, seen);
                }
            }, [packet, state, use_gpu](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &ctx)
            {
                cmd->SetRenderTargetLoadAction(ctx._rg_handles._motion_vector_tex, ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(ctx._rg_handles._depth_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(ctx._rg_handles._motion_vector_tex, ctx._rg_handles._depth_target);
                if (use_gpu)
                    Impl::DrawBatchesIndirect(cmd, *state, 2);
                else
                    Impl::DrawBatches(cmd, packet->_batches, 2);
            });
        }
        else if (stage == kWireframeStage)
        {
            if (!packet->_use_gpu_main && packet->_batches.empty())
                return;
            if (packet->_use_gpu_main && (!packet->_main_gpu_state || packet->_main_gpu_state->_empty))
                return;
            if (packet->_use_gpu_main && !packet->_main_gpu_handles_ready)
                return;
            const auto state = packet->_main_gpu_state;
            const RDG::RGHandle args_handle = packet->_main_args_handle;
            const RDG::RGHandle visible_handle = packet->_main_visible_handle;
            const bool use_gpu = packet->_use_gpu_main;
            graph.AddPass("FoliageWireframe", {}, [packet, state, args_handle, visible_handle, use_gpu, &data](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(data.FinalColorHandle(), EResourceUsage::kWriteRTV);
                data.FinalColorHandle() = builder.Write(data.FinalColorHandle());
                builder.Read(data.FinalDepthHandle(), EResourceUsage::kDSV);
                if (use_gpu)
                {
                    builder.Read(args_handle, EResourceUsage::kIndirectArgument);
                    builder.Read(visible_handle, EResourceUsage::kReadSRV);
                }
                std::unordered_set<const GpuResource *> seen;
                if (use_gpu)
                    Impl::ReadBucketResources(builder, state->_bucket_draws, false, seen);
                else
                {
                    for (const auto &batch : packet->_batches)
                        Impl::ReadBatchResources(builder, batch, false, seen);
                }
            }, [packet, state, use_gpu](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &ctx)
            {
                cmd->SetRenderTargetLoadAction(ctx.FinalColorHandle(), ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(ctx.FinalDepthHandle(), ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(ctx.FinalColorHandle(), ctx.FinalDepthHandle());
                if (use_gpu)
                    Impl::DrawBatchesIndirect(cmd, *state, 3);
                else
                    Impl::DrawBatches(cmd, packet->_batches, 3);
            });
        }
    }
}
