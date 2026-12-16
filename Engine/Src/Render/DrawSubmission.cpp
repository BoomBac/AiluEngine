#include "Render/DrawSubmissionRegistry.h"
#include "Render/Shader.h"
#include "Render/SceneDrawSubmission.h"
#include "Framework/Common/ScratchAllocator.h"
#include "Framework/Core/Containers/AllocatorContainers.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include "Render/Material.h"
#include "Render/RenderingData.h"
#include <algorithm>
#include <cmath>

namespace Ailu::Render
{
    namespace
    {
        size_t CombineHash(size_t seed, u64 value)
        {
            // These process-local IDs are already integers; avoid MSVC's byte-by-byte FNV hash for every field.
            return seed ^ (static_cast<size_t>(value) + static_cast<size_t>(0x9e3779b9u) + (seed << 6u) + (seed >> 2u));
        }

        template<typename key_t>
        u32 InternKey(std::unordered_map<key_t, u32> &registry, const key_t &key)
        {
            const auto found = registry.find(key);
            if (found != registry.end())
                return found->second;
            const u32 id = static_cast<u32>(registry.size() + 1u);
            registry.emplace(key, id);
            return id;
        }
    }

    QueuedDrawItem MakeQueuedDrawItem(u32 render_queue, const RenderableObjectData &object, Material *material,
                                      u16 pass_index, bool force_alpha_test,
                                      u32 variant_override_hash, u16 stencil_ref_override)
    {
        QueuedDrawItem item{};
        AL_ASSERT(render_queue <= 0xffffu);
        item._command._vertex_buffer = object._vertex_buffer;
        item._command._index_buffer = object._index_buffer;
        item._command._material = material;
        item._primitive_draw_data._primitive_base = object._primitive_index;
        item._command._submesh_index = object._submesh_index;
        item._command._pass_index = pass_index;
        item._render_queue = render_queue;
        item._view_depth = object._distance_to_cam;
        const auto *shader = material != nullptr ? material->GetActiveShader() : nullptr;
        if (shader == nullptr || pass_index >= shader->PassCount())
        {
            item._command._material = nullptr;
            return item;
        }
        item._command._variant_hash = variant_override_hash != UINT32_MAX
            ? variant_override_hash : material->ActiveVariantHash(pass_index);
        item._command._stencil_ref = stencil_ref_override != UINT16_MAX
            ? stencil_ref_override : ((object._flags & kPrimitivePerObjectMotion) ? 1u : 0u);
        item._command._flags = kPreparedDrawAllowInstancing;
        if (render_queue >= Shader::kRenderQueueTransparent)
            item._command._flags = kPreparedDrawPreserveOrder;
        if (force_alpha_test)
            item._command._flags |= kPreparedDrawForceAlphaTest;
        if (force_alpha_test && variant_override_hash == UINT32_MAX)
            item._command._variant_hash = material->GetShadowVariantHash(pass_index, false, true);
        if (shader != nullptr)
        {
            auto raster_state = shader->PipelineRasterizerState(pass_index);
            raster_state._cull_mode = material->GetCullMode();
            raster_state.Hash(RasterizerState::_s_hash_obj.GenHash(raster_state));
            const DrawPipelineStateKey pipeline_key{
                shader->ID(), item._command._variant_hash, pass_index,
                shader->PipelineBlendState(pass_index).Hash(), raster_state.Hash(),
                shader->PipelineDepthStencilState(pass_index).Hash(),
                static_cast<u8>(shader->PipelineTopology(pass_index))};
            const MaterialStateKey material_key{material->ID(), material->DrawStateVersion(),
                                                 item._command._variant_hash, pass_index};
            const auto state_ids = material->GetDrawSubmissionStateIds(pipeline_key, material_key);
            item._command._pipeline_state_id = state_ids._pipeline_state_id;
            item._command._material_state_id = state_ids._material_state_id;
            item._submission_cache_hit = state_ids._cache_hit;
        }
        else
        {
            const MaterialStateKey material_key{material->ID(), material->DrawStateVersion(),
                                                 item._command._variant_hash, pass_index};
            item._command._material_state_id = DrawSubmissionRegistry::Get().InternMaterial(material_key);
        }
        item._command._geometry_id = object._geometry_id;
        const DrawStateBucketKey bucket_key{item._command._pipeline_state_id,
            item._command._material_state_id, item._command._geometry_id,
            render_queue, item._command._stencil_ref, static_cast<u16>(item._command._flags)};
        item._command._state_bucket_id = DrawSubmissionRegistry::Get().InternBucket(bucket_key);
        return item;
    }

    void EmitQueuedDraws(CommandBuffer *cmd, std::span<const QueuedDrawItem> items,
                         EDrawSortPolicy policy)
    {
        // Each emitted pass captures its own uploaded buffer data version in its draw snapshots.
        FrameResource::Active()->ResetPrimitiveIndices();
        struct QueuedDrawBatch
        {
            u32 _item_index = 0u;
            u32 _instance_count = 0u;
            i32 _instance_index_offset = -1;
            bool _use_instance_index = false;
        };

        CommandRenderingStatesData submission_stats{};
        submission_stats.DrawSortItemCount = items.size();
        for (const auto &item : items)
        {
            if (item._submission_cache_hit)
                ++submission_stats.MaterialSubmissionCacheHitCount;
            else
            {
                ++submission_stats.MaterialSubmissionCacheMissCount;
                ++submission_stats.PipelineInternCount;
                ++submission_stats.MaterialInternCount;
            }
        }
        if (items.size() > 1u && policy != EDrawSortPolicy::kSubmissionOrder)
        {
            struct SortedDrawRef
            {
                DrawSortKey _sort_key{};
                u32 _item_index = 0u;
            };
            ScratchScope scratch(GetThreadScratchAllocator());
            ScratchVector<SortedDrawRef> sorted_refs(scratch.Resource());
            sorted_refs.reserve(items.size());
            for (u32 item_index = 0u; item_index < items.size(); ++item_index)
            {
                const PreparedDrawCommand &command = items[item_index]._command;
                DrawSortInput sort_input{};
                sort_input._render_queue = items[item_index]._render_queue;
                sort_input._depth_bucket = policy == EDrawSortPolicy::kTransparent
                    ? QuantizeTransparentDepth(items[item_index]._view_depth, 0.0f, 10000.0f)
                    : QuantizeOpaqueDepth(items[item_index]._view_depth, 0.0f, 10000.0f);
                sort_input._pipeline_state_id = command._pipeline_state_id;
                sort_input._material_state_id = command._material_state_id;
                sort_input._state_bucket_id = command._state_bucket_id;
                sort_input._submission_index = item_index;
                sorted_refs.emplace_back(SortedDrawRef{BuildDrawSortKey(policy, sort_input), item_index});
            }
#if AILU_ENABLE_ENGINE_PROFILER || defined(TRACY_ENABLE)
            std::sort(sorted_refs.begin(), sorted_refs.end(), [&submission_stats](const SortedDrawRef &lhs, const SortedDrawRef &rhs)
            {
                ++submission_stats.DrawSortCompareCount;
                return lhs._sort_key < rhs._sort_key;
            });
#else
            std::sort(sorted_refs.begin(), sorted_refs.end(), [](const SortedDrawRef &lhs, const SortedDrawRef &rhs)
            {
                return lhs._sort_key < rhs._sort_key;
            });
#endif

            ScratchVector<QueuedDrawBatch> batches(scratch.Resource());
            batches.reserve(items.size());
            for (u32 begin = 0u; begin < sorted_refs.size();)
            {
                u32 end = begin + 1u;
                while (end < sorted_refs.size())
                {
#if AILU_ENABLE_ENGINE_PROFILER || defined(TRACY_ENABLE)
                    ++submission_stats.DrawBatchCompareCount;
#endif
                    const PreparedDrawCommand &lhs = items[sorted_refs[begin]._item_index]._command;
                    const PreparedDrawCommand &rhs = items[sorted_refs[end]._item_index]._command;
                    if (lhs._state_bucket_id == 0u || lhs._state_bucket_id != rhs._state_bucket_id
                        || (lhs._flags & kPreparedDrawAllowInstancing) == 0u
                        || (lhs._flags & kPreparedDrawPreserveOrder) != 0u)
                        break;
                    ++end;
                }
                const u32 item_index = sorted_refs[begin]._item_index;
                const u32 instance_count = end - begin;
                const u32 primitive_base = items[item_index]._primitive_draw_data._primitive_base;
                bool is_contiguous = true;
                for (u32 index = begin + 1u; index < end; ++index)
                {
                    const u32 primitive_index = items[sorted_refs[index]._item_index]._primitive_draw_data._primitive_base;
                    if (primitive_index != primitive_base + index - begin)
                    {
                        is_contiguous = false;
                        break;
                    }
                }
                if (!is_contiguous)
                {
                    ++submission_stats.DrawNonContiguousBatchCount;
                    auto allocation = FrameResource::Active()->AllocatePrimitiveIndices(instance_count);
                    for (u32 index = 0u; index < instance_count; ++index)
                        allocation._cpu_ptr[index] = items[sorted_refs[begin + index]._item_index]
                            ._primitive_draw_data._primitive_base;
                    batches.emplace_back(QueuedDrawBatch{item_index, instance_count,
                                                         static_cast<i32>(allocation._offset), true});
                }
                else
                    batches.emplace_back(QueuedDrawBatch{item_index, instance_count, -1, false});
                ++submission_stats.DrawStateBucketCount;
                ++submission_stats.DrawBatchCount;
                if (instance_count > 1u)
                {
                    ++submission_stats.DrawInstancedBatchCount;
                    submission_stats.DrawInstancedPrimitiveCount += instance_count;
                }
                begin = end;
            }

            FrameResource::Active()->UploadPrimitiveIndices();
            for (const QueuedDrawBatch &batch : batches)
            {
                const PreparedDrawCommand &command = items[batch._item_index]._command;
                if (command._material == nullptr)
                    continue;
                cmd->SetStencilReference(static_cast<u8>(command._stencil_ref));
                CBufferPrimitiveDrawData draw_data = items[batch._item_index]._primitive_draw_data;
                if (batch._use_instance_index)
                {
                    draw_data._instance_index_offset = batch._instance_index_offset;
                    draw_data._flags |= kPrimitiveDrawUseInstanceIndex;
                }
                cmd->DrawSceneMesh(command._vertex_buffer, command._index_buffer, command._material,
                                   command._submesh_index, command._pass_index,
                                   draw_data, batch._instance_count, command._variant_hash);
            }
            cmd->AddDrawSubmissionStats(submission_stats);
            return;
        }

        ScratchScope scratch(GetThreadScratchAllocator());
        ScratchVector<QueuedDrawBatch> batches(scratch.Resource());
        batches.reserve(items.size());
        for (u32 item_index = 0u; item_index < items.size();)
        {
            const auto &item = items[item_index];
            u32 batch_end = item_index + 1u;
            while (batch_end < items.size())
            {
                ++submission_stats.DrawBatchCompareCount;
                    if (item._command._state_bucket_id == 0u ||
                        item._command._state_bucket_id != items[batch_end]._command._state_bucket_id ||
                        (item._command._flags & kPreparedDrawAllowInstancing) == 0u ||
                        (item._command._flags & kPreparedDrawPreserveOrder) != 0u)
                    break;
                ++batch_end;
            }
            const u32 instance_count = batch_end - item_index;
            ++submission_stats.DrawStateBucketCount;
            ++submission_stats.DrawBatchCount;
            if (instance_count > 1u)
            {
                ++submission_stats.DrawInstancedBatchCount;
                submission_stats.DrawInstancedPrimitiveCount += instance_count;
            }
            const u32 primitive_base = item._primitive_draw_data._primitive_base;
            bool is_contiguous = true;
            for (u32 index = item_index + 1u; index < batch_end; ++index)
            {
                if (items[index]._primitive_draw_data._primitive_base != primitive_base + index - item_index)
                {
                    is_contiguous = false;
                    break;
                }
            }
            if (!is_contiguous)
            {
                ++submission_stats.DrawNonContiguousBatchCount;
                auto allocation = FrameResource::Active()->AllocatePrimitiveIndices(instance_count);
                for (u32 index = 0u; index < instance_count; ++index)
                    allocation._cpu_ptr[index] = items[item_index + index]._primitive_draw_data._primitive_base;
                batches.emplace_back(QueuedDrawBatch{item_index, instance_count,
                                                     static_cast<i32>(allocation._offset), true});
            }
            else
                batches.emplace_back(QueuedDrawBatch{item_index, instance_count, -1, false});
            item_index = batch_end;
        }

        // Draw snapshots capture a buffer data version.  Upload the complete indirection table before
        // constructing any draw command so every batch binds this frame's version rather than the prior slot's.
        FrameResource::Active()->UploadPrimitiveIndices();
        for (const QueuedDrawBatch &batch: batches)
        {
            const auto &item = items[batch._item_index];
            const PreparedDrawCommand &command = item._command;
            if (command._material == nullptr)
                continue;
            cmd->SetStencilReference(static_cast<u8>(command._stencil_ref));
            CBufferPrimitiveDrawData draw_data = item._primitive_draw_data;
            if (batch._use_instance_index)
            {
                draw_data._instance_index_offset = batch._instance_index_offset;
                draw_data._flags |= kPrimitiveDrawUseInstanceIndex;
            }
            cmd->DrawSceneMesh(command._vertex_buffer, command._index_buffer, command._material,
                               command._submesh_index, command._pass_index,
                               draw_data, batch._instance_count, command._variant_hash);
        }
        cmd->AddDrawSubmissionStats(submission_stats);
    }

    u16 QuantizeOpaqueDepth(f32 view_depth, f32 near_plane, f32 far_plane)
    {
        const f32 safe_near = std::max(near_plane, 0.0f);
        const f32 safe_far = std::max(far_plane, safe_near + 0.001f);
        const f32 normalized = std::clamp((view_depth - safe_near) / (safe_far - safe_near), 0.0f, 1.0f);
        return static_cast<u16>(normalized * 4095.0f + 0.5f);
    }

    u16 QuantizeTransparentDepth(f32 view_depth, f32 near_plane, f32 far_plane)
    {
        const f32 safe_near = std::max(near_plane, 0.0f);
        const f32 safe_far = std::max(far_plane, safe_near + 0.001f);
        const f32 normalized = std::clamp((view_depth - safe_near) / (safe_far - safe_near), 0.0f, 1.0f);
        return static_cast<u16>(normalized * 65535.0f + 0.5f);
    }

    DrawSortKey BuildDrawSortKey(EDrawSortPolicy policy, const DrawSortInput &input)
    {
        DrawSortKey key{};
        switch (policy)
        {
        case EDrawSortPolicy::kSubmissionOrder:
            key._low = input._submission_index;
            break;
        case EDrawSortPolicy::kShadow:
            key._high = (static_cast<u64>(input._pipeline_state_id) << 32u) | input._material_state_id;
            key._low = (static_cast<u64>(input._state_bucket_id) << 32u) | input._depth_bucket;
            break;
        case EDrawSortPolicy::kTransparent:
            key._high = (static_cast<u64>(input._render_queue) << 32u) | (0xffffu - input._depth_bucket);
            key._low = input._submission_index;
            break;
        case EDrawSortPolicy::kDepthOnly:
            key._high = (static_cast<u64>(input._render_queue) << 48u)
                | (static_cast<u64>(input._depth_bucket) << 32u) | input._pipeline_state_id;
            key._low = (static_cast<u64>(input._state_bucket_id) << 32u) | input._submission_index;
            break;
        case EDrawSortPolicy::kOpaque:
        default:
            key._high = (static_cast<u64>(input._render_queue & 0xffffu) << 48u)
                | (static_cast<u64>(input._depth_bucket) << 32u) | input._pipeline_state_id;
            key._low = (static_cast<u64>(input._material_state_id) << 32u) | input._state_bucket_id;
            break;
        }
        return key;
    }

    bool CanMergeInstances(const VisibleDrawItem &lhs, const VisibleDrawItem &rhs)
    {
        if (lhs._state_bucket_id == 0u || lhs._state_bucket_id != rhs._state_bucket_id)
            return false;
        const PreparedDrawCommand *command = lhs._command;
        return command != nullptr && rhs._command != nullptr
            && (command->_flags & kPreparedDrawAllowInstancing) != 0u
            && (command->_flags & kPreparedDrawPreserveOrder) == 0u;
    }

    DrawSubmissionRegistry &DrawSubmissionRegistry::Get()
    {
        static DrawSubmissionRegistry s_registry;
        return s_registry;
    }

    u32 DrawSubmissionRegistry::InternPipeline(const DrawPipelineStateKey &key) { return InternKey(_pipelines, key); }
    u32 DrawSubmissionRegistry::InternMaterial(const MaterialStateKey &key) { return InternKey(_materials, key); }
    u32 DrawSubmissionRegistry::InternGeometry(const DrawGeometryKey &key) { return InternKey(_geometries, key); }
    u32 DrawSubmissionRegistry::InternBucket(const DrawStateBucketKey &key) { return InternKey(_buckets, key); }
}

size_t std::hash<Ailu::Render::DrawPipelineStateKey>::operator()(const Ailu::Render::DrawPipelineStateKey &key) const noexcept
{
    size_t seed = 0u;
    seed = Ailu::Render::CombineHash(seed, key._shader_id);
    seed = Ailu::Render::CombineHash(seed, key._variant_hash);
    seed = Ailu::Render::CombineHash(seed, key._pass_index);
    seed = Ailu::Render::CombineHash(seed, key._blend_hash);
    seed = Ailu::Render::CombineHash(seed, key._raster_hash);
    seed = Ailu::Render::CombineHash(seed, key._depth_hash);
    return Ailu::Render::CombineHash(seed, key._topology);
}

size_t std::hash<Ailu::Render::MaterialStateKey>::operator()(const Ailu::Render::MaterialStateKey &key) const noexcept
{
    size_t seed = 0u;
    seed = Ailu::Render::CombineHash(seed, key._material_id);
    seed = Ailu::Render::CombineHash(seed, key._draw_state_version);
    seed = Ailu::Render::CombineHash(seed, key._variant_hash);
    return Ailu::Render::CombineHash(seed, key._pass_index);
}

size_t std::hash<Ailu::Render::DrawGeometryKey>::operator()(const Ailu::Render::DrawGeometryKey &key) const noexcept
{
    size_t seed = 0u;
    seed = Ailu::Render::CombineHash(seed, key._vertex_buffer._index);
    seed = Ailu::Render::CombineHash(seed, key._vertex_buffer._generation);
    seed = Ailu::Render::CombineHash(seed, key._index_buffer._index);
    seed = Ailu::Render::CombineHash(seed, key._index_buffer._generation);
    seed = Ailu::Render::CombineHash(seed, key._vertex_buffer_id);
    seed = Ailu::Render::CombineHash(seed, key._index_buffer_id);
    seed = Ailu::Render::CombineHash(seed, key._index_start);
    seed = Ailu::Render::CombineHash(seed, key._index_count);
    return Ailu::Render::CombineHash(seed, key._submesh_index);
}

size_t std::hash<Ailu::Render::DrawStateBucketKey>::operator()(const Ailu::Render::DrawStateBucketKey &key) const noexcept
{
    size_t seed = 0u;
    seed = Ailu::Render::CombineHash(seed, key._pipeline_state_id);
    seed = Ailu::Render::CombineHash(seed, key._material_state_id);
    seed = Ailu::Render::CombineHash(seed, key._geometry_id);
    seed = Ailu::Render::CombineHash(seed, key._render_queue);
    seed = Ailu::Render::CombineHash(seed, key._stencil_ref);
    return Ailu::Render::CombineHash(seed, key._flags);
}
