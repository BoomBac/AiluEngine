#pragma once

#include "Render/PsoRuntimeTypes.h"
#include "Render/PsoKey.h"
#include "Render/RenderingStates.h"
#include "Render/CoreType.h"
#include "Render/FrameDebugger/FrameCaptureReason.h"
#include "RHI/Types/PipelineDesc.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/Containers/Array.h"
#include "Framework/Core/Containers/Vector.h"
#include <atomic>
#include <span>

namespace Ailu
{
    namespace Render
    {
        namespace FrameDebugger
        {
            class FrameCaptureWriter;
        }
    }
}

namespace Ailu::Render
{
    struct GraphicsPsoRequest;
    class GraphicsPipelineStateObject;
    class Shader;
    class GpuResource;

    // Recording-local graphics replay record. Names and compute state have already been resolved in the frame snapshot.
    struct ResolvedPipelineBinding
    {
        GpuResource *_p_resource;
        EBindResDescType _res_type;
        u16 _slot;
        u16 _priority;
        PipelineResource::AddiInfo _addi_info;
    };

    class AILU_API CommandRecordingContext
    {
    public:
        // Runtime cache misses, including successful synchronous creation. Preview callers conservatively retry.
        static u64 PSOMissCount() { return s_pso_miss_count.load(std::memory_order_relaxed); }
        void Clear();
        void ConfigureShader(Shader* shader, u16 pass_index, ShaderVariantHash variant_hash);
        void ConfigureVertexInputLayout(const u8 &hash);
        void ConfigureTopology(ETopology topology);
        // IA list/strip selection is command-local, including when two requests share the same native PSO family.
        void ConfigureTopology(RHI::EPrimitiveTopology topology);
        void ConfigureStencilReference(u8 reference) { _stencil_ref = reference; }
        void ConfigureBlendState(const u8 &hash);
        void ConfigureRasterizerState(const u8 &hash);
        void ConfigureDepthStencilState(const u8 &hash);
        void SetRenderTargetState(EALGFormat color_format, EALGFormat depth_format, u8 color_rt_id = 0);
        void SetRenderTargetState(EALGFormat color_format, u8 color_rt_id = 0);
        void ResetRenderTargetState();
        void SubmitBindResource(const ResolvedPipelineBinding &resource)
        {
            ++_rendering_states_data.PipelineResourceSubmitCount;
            _resolved_bind_res.emplace_back(resource);
        };
        GraphicsPipelineStateObject *FindMatchPSO();
        CommandRenderingStatesData& RenderingStatesData() { return _rendering_states_data; }
        void AccumulateRenderingStatesData(const CommandRenderingStatesData &data) { _rendering_states_data.Accumulate(data); }
        std::span<const ResolvedPipelineBinding> ResolvedBindResources() const { return _resolved_bind_res.View(); }
        void ClearResolvedBindResources() { _resolved_bind_res.clear(); }
    private:
        struct RuntimePsoCacheSlot
        {
            u64 _hash = 0u;
            u64 _shader_revision = 0u;
            RuntimePsoKey _key{};
            Ref<const GraphicsPsoRequest> _request;
            Ref<GraphicsPipelineStateObject> _pso;
            PsoKey _pso_key{};
            bool _valid = false;
        };

        void MarkPSODirty()
        {
            _is_pso_dirty = true;
            _pso_creation_attempted = false;
        }
#if AILU_ENABLE_FRAME_DEBUGGER
        FrameDebugger::EPsoDirtyReason _capture_pso_dirty_reasons = FrameDebugger::EPsoDirtyReason::kNone;
        FrameDebugger::FrameCaptureWriter *_capture_writer = nullptr;
    public:
        void SetCaptureWriter(FrameDebugger::FrameCaptureWriter *writer) { _capture_writer = writer; }
#endif

    public:
        void MarkPSODirty(FrameDebugger::EPsoDirtyReason reason)
        {
            _is_pso_dirty = true;
            _pso_creation_attempted = false;
#if AILU_ENABLE_FRAME_DEBUGGER
            _capture_pso_dirty_reasons = _capture_pso_dirty_reasons | reason;
#endif
        }

#if AILU_ENABLE_FRAME_DEBUGGER
        FrameDebugger::EPsoDirtyReason TakePsoDirtyReasons()
        {
            FrameDebugger::EPsoDirtyReason r = _capture_pso_dirty_reasons;
            _capture_pso_dirty_reasons = FrameDebugger::EPsoDirtyReason::kNone;
            return r;
        }
#endif
        // Inline fixed-capacity buffer for the common case (<= 64 draw bindings) with vector overflow for rare outliers.
        struct ResolvedBindingBuffer
        {
            static constexpr u32 kInlineCapacity = 64u;
            Array<ResolvedPipelineBinding, kInlineCapacity> _inline_entries{};
            Vector<ResolvedPipelineBinding> _overflow;
            u32 _count = 0u;
            bool _use_overflow = false;

            void emplace_back(const ResolvedPipelineBinding &resource)
            {
                if (_use_overflow)
                {
                    _overflow.emplace_back(resource);
                    ++_count;
                    return;
                }
                if (_count < kInlineCapacity)
                {
                    _inline_entries[_count++] = resource;
                    return;
                }
                _overflow.reserve(kInlineCapacity * 2u);
                _overflow.assign(_inline_entries.begin(), _inline_entries.end());
                _overflow.emplace_back(resource);
                ++_count;
                _use_overflow = true;
            }

            void clear()
            {
                if (_use_overflow)
                {
                    _overflow.clear();
                    _use_overflow = false;
                }
                _count = 0u;
            }

            std::span<const ResolvedPipelineBinding> View() const
            {
                const ResolvedPipelineBinding *data = _use_overflow ? _overflow.data() : _inline_entries.data();
                return std::span<const ResolvedPipelineBinding>(data, _count);
            }
        };

        ResolvedBindingBuffer _resolved_bind_res;
        RenderTargetState _render_target_state;
        inline static std::atomic<u64> s_pso_miss_count{0u};
        PsoKey _current_key{};
        Ref<const GraphicsPsoRequest> _current_request;
        BlendState _blend_state;
        RasterizerState _raster_state;
        DepthStencilState _depth_stencil_state;
        u64 _shader_revision = 0;
        ObjectId _current_shader_id = 0u;
        u8 _hash_input_layout = 0u;
        Ref<GraphicsPipelineStateObject> _current_pso;
        Array<RuntimePsoCacheSlot, 64u> _local_runtime_pso_cache{};
        ETopology _current_topology = ETopology::kTriangle;
        RHI::EPrimitiveTopology _current_primitive_topology = RHI::EPrimitiveTopology::kTriangleList;
        u8 _stencil_ref = 0u;
        bool _is_pso_dirty = true;
        bool _pso_creation_attempted = false;
        Shader* _current_shader = nullptr;
        u16 _current_pass_index = 0u;
        ShaderVariantHash _current_variant_hash = 0u;
        CommandRenderingStatesData _rendering_states_data;
    };
}
