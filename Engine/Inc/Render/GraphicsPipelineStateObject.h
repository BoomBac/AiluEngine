#pragma once
#ifndef __GFX_PIPELINE_STATE_H__
#define __GFX_PIPELINE_STATE_H__

#include <atomic>
#include <condition_variable>
#include <deque>
#include <span>
#include <utility>

#include "AlgFormat.h"
#include "Framework/Common/Container.hpp"
#include "Framework/Common/Hash.hpp"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Common/Path.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Core/Containers/Array.h"
#include "PipelineState.h"
#include "RenderingStates.h"
#include "CoreType.h"
#include "Shader.h"
#include "PsoKey.h"
#include "Render/PsoRuntimeTypes.h"
#include "Render/CommandRecordingContext.h"
#include "PsoRecipeCache.h"
#include "RHI/Types/PipelineDesc.h"
#include "Render/FrameDebugger/FrameCaptureReason.h"


//ref
//https://zhuanlan.zhihu.com/p/582020846
//https://alpqr.github.io/qtrhi/qrhigraphicspipeline.html#CompareOp-enum
//https://learn.microsoft.com/en-us/windows/win32/direct3d12/managing-graphics-pipeline-state-in-direct3d-12

namespace Ailu::Render::FrameDebugger { class FrameCaptureWriter; }

namespace Ailu::Render
{
    struct GraphicsPipelineStateInitializer
    {
        AILU_API GraphicsPipelineStateInitializer();
        VertexInputLayout _input_layout;
        Shader *_p_vertex_shader = nullptr;
        Shader *_p_pixel_shader = nullptr;
        ETopology _topology = ETopology::kTriangle;
        BlendState _blend_state;
        RasterizerState _raster_state;
        DepthStencilState _depth_stencil_state;
        RenderTargetState _rt_state;

        static GraphicsPipelineStateInitializer GetNormalOpaquePSODesc()
        {
            GraphicsPipelineStateInitializer pso_desc{};
            pso_desc._blend_state = BlendState{};
            pso_desc._depth_stencil_state = TStaticDepthStencilState<true, ECompareFunc::kLess>::GetRHI();
            pso_desc._rt_state = RenderTargetState{};
            pso_desc._topology = ETopology::kTriangle;
            pso_desc._raster_state = TStaticRasterizerState<ECullMode::kBack, EFillMode::kSolid>::GetRHI();
            return pso_desc;
        }

        static GraphicsPipelineStateInitializer GetNormalTransparentPSODesc()
        {
            GraphicsPipelineStateInitializer pso_desc{};
            pso_desc._blend_state = TStaticBlendState<true, EBlendFactor::kSrcAlpha, EBlendFactor::kOneMinusSrcAlpha>::GetRHI();
            pso_desc._rt_state = RenderTargetState{};
            pso_desc._depth_stencil_state = TStaticDepthStencilState<false, ECompareFunc::kAlways>::GetRHI();
            pso_desc._topology = ETopology::kTriangle;
            pso_desc._raster_state = TStaticRasterizerState<ECullMode::kBack, EFillMode::kSolid>::GetRHI();
            return pso_desc;
        }
    };



    struct GraphicsPsoRequest
    {
        virtual ~GraphicsPsoRequest() = default;
        GraphicsPipelineStateInitializer _state;
        RHI::GraphicsPipelineDesc _pipeline_desc;
        GraphicsPsoKeyDesc _description;
        PsoKey _key;
        std::vector<std::uint8_t> _canonical_bytes;
        ObjectId _shader_id = 0;
        ObjectId _pixel_shader_id = 0;
        u64 _shader_revision = 0;
        u16 _pass_index = 0u;
        ShaderVariantHash _variant_hash = 0u;
        PsoKey _artifact_fingerprint{};
        std::vector<std::string> _variant_keywords;
        String _shader_name;
        String _shader_uri;
        String _pass_name;
    };

    enum class EPsoStatus : u8
    {
        kMissing,
        kPending,
        kReady,
        kFailed,
        kStale,
    };

    enum class EPsoRequestPolicy : u8
    {
        kMustComplete,
        kMayDefer,
        kPrewarm,
    };

    struct PsoHandle
    {
        PsoKey _key{};
        u64 _generation = 0u;
        bool IsValid() const { return _generation != 0u; }
    };

    struct PsoRuntimeStats
    {
        u64 _native_create_count = 0u;
        u64 _ready_count = 0u;
        u64 _failed_count = 0u;
        u64 _new_request_count = 0u;
        u64 _ready_hit_count = 0u;
        u64 _pending_hit_count = 0u;
        u64 _failed_hit_count = 0u;
        u64 _max_concurrent_native_create_count = 0u;
    };

    struct PsoPrewarmBudget
    {
        // Maximum records resolved per resource-update tick; Graphics native creation uses bounded batches.
        u32 _max_records = 4u;
        u32 _max_concurrent = 1u;
    };

    struct PsoPrewarmStats
    {
        u64 _seen_count = 0u;
        u64 _loaded_count = 0u;
        u64 _stale_count = 0u;
        u64 _queued_count = 0u;
        u64 _ready_count = 0u;
        u64 _failed_count = 0u;
        bool _complete = false;
    };

    class CommandBuffer;
    class GraphicsPipelineStateObject : public GpuResource
    {
    public:
        AILU_API static Ref<const GraphicsPsoRequest> BuildRequest(
            const GraphicsPipelineStateInitializer &initializer, u16 pass_index = 0,
            ShaderVariantHash variant_hash = 0);
        AILU_API static Ref<const GraphicsPsoRequest> BuildRequest(
            const GraphicsPipelineStateInitializer &initializer, const RHI::GraphicsPipelineDesc &pipeline_desc,
            u16 pass_index = 0, ShaderVariantHash variant_hash = 0);
        AILU_API static Ref<GraphicsPipelineStateObject> Create(const GraphicsPipelineStateInitializer &initializer,
                                                               u16 pass_index = 0, ShaderVariantHash variant_hash = 0);
        AILU_API static Ref<GraphicsPipelineStateObject> Create(const Ref<const GraphicsPsoRequest> &request);
        GraphicsPipelineStateObject(const Ref<const GraphicsPsoRequest> &request);
        virtual ~GraphicsPipelineStateObject() = default;
        virtual bool IsCompilationComplete() const { return true; }
        virtual void WaitForCompilation() const {}
        bool IsValidPipelineResource(const EBindResDescType &res_type, i16 slot) const;
        bool IsValidPipelineResource(const EBindResDescType &res_type, const String &name) const;
        const PsoKey &Hash() const { return _request->_key; }
        const Ref<const GraphicsPsoRequest> &Request() const { return _request; }
        const String &SlotToName(u8 slot) const;
        const i16 NameToSlot(const String &name) const;
        const GraphicsPipelineStateInitializer &StateDescriptor() const { return _state_desc; };
        u32 GetBindResourceSignature() const { return _bind_res_signature; };

    protected:
        u8 _per_frame_cbuf_bind_slot = 255u;
        std::set<String> _defines;
        String _pass_name;
        const std::unordered_map<std::string, ShaderBindResourceInfo> *_p_bind_res_desc_infos = nullptr;
        std::unordered_multimap<i16, EBindResDescType> _bind_res_desc_type_lut;
        std::unordered_map<u8, String> _bind_res_name_lut;
        const Ref<const GraphicsPsoRequest> _request;
        GraphicsPipelineStateInitializer _state_desc;
        u8 _stencil_ref = 0u;
        u32 _bind_res_signature = 0u;
        u16 _max_slot = 0u;
    };

    class AILU_API GraphicsPipelineStateMgr
    {
        friend class CommandRecordingContext;

    public:
        static void Init(const Path &project_library_root, bool writable);
        static void Shutdown();
        static GraphicsPipelineStateMgr &Get();
        static GraphicsPipelineStateMgr *TryGet();
        static void BuildPSOCache();
        static GraphicsPipelineStateObject *AddPSO(Ref<GraphicsPipelineStateObject> p_gpso);
        GraphicsPipelineStateMgr();
        ~GraphicsPipelineStateMgr();
        void Close();
        PsoHandle GetOrRequest(const Ref<const GraphicsPsoRequest> &request,
                               EPsoRequestPolicy policy = EPsoRequestPolicy::kMustComplete);
        Ref<const GraphicsPsoRequest> FindRuntimeRequest(const RuntimePsoKey &key) const;
        bool TryAcquireRuntimeReady(const RuntimePsoKey &key, Ref<const GraphicsPsoRequest> &out_request,
                                    Ref<GraphicsPipelineStateObject> &out_pso, PsoKey &out_pso_key);
        void RegisterRuntimeRequest(const RuntimePsoKey &key, const Ref<const GraphicsPsoRequest> &request);
        PsoHandle RetryFailed(const Ref<const GraphicsPsoRequest> &request,
                              EPsoRequestPolicy policy = EPsoRequestPolicy::kMustComplete);
        Ref<GraphicsPipelineStateObject> TryAcquireReady(const PsoHandle &handle);
        Ref<GraphicsPipelineStateObject> TryAcquireReady(const GraphicsPsoRequest &request);
        Ref<GraphicsPipelineStateObject> EnsureReady(const PsoHandle &handle);
        EPsoStatus GetStatus(const PsoHandle &handle) const;
        String GetFailure(const PsoHandle &handle) const;
        PsoRuntimeStats GetRuntimeStats() const;
        void CaptureComputeRecipe(const PsoRecipeArtifact &recipe);
        void PrewarmRecipes(const PsoPrewarmBudget &budget = {});
        void TickRecipePrewarm();
        bool LoadPackageRecipes(const Path &recipe_path);
        PsoPrewarmStats GetPrewarmStats() const;
        GraphicsPipelineStateObject *FindReadyPSO(const GraphicsPsoRequest &request);
        void ProcessPendingShaderCompiles();
        bool HasPendingShaderCompiles() const;
        void OnShaderCompiled(Shader *shader, u16 pass_id, ShaderVariantHash variant_hash);
        static constexpr u32 kMaxPendingShaderCompiles = 256u;

    private:
        struct ShaderCompiledInfo
        {
            GpuResourceHandle _shader_handle;
            ObjectId _shader_id = kInvalidObjectId;
            u16 _pass_index;
            ShaderVariantHash _variant_hash;
        };
        struct PsoEntry
        {
            PsoKey _key{};
            Ref<const GraphicsPsoRequest> _request;
            Ref<GraphicsPipelineStateObject> _pso;
            EPsoStatus _status = EPsoStatus::kPending;
            u64 _generation = 0u;
            bool _producer_claimed = false;
            String _failure;
            std::condition_variable _completion;
        };

        using PsoEntryRef = std::shared_ptr<PsoEntry>;

        void ProcessCompiledShader(const ShaderCompiledInfo &info);
        Ref<GraphicsPipelineStateObject> CreatePSO(const Ref<const GraphicsPsoRequest> &request);
        void CreateEntry(const PsoEntryRef &entry);
        void CompleteEntry(const PsoEntryRef &entry, bool wait);
        void PublishFailure(const PsoEntryRef &entry, const String &failure);
        PsoHandle MakeHandle(const PsoEntryRef &entry) const;

        mutable std::mutex _pso_lock;
        HashMap<PsoKey, PsoEntryRef, PsoKeyHash> _pso_library{};
        HashMap<RuntimePsoKey, PsoEntryRef, RuntimePsoKeyHash> _runtime_library;
        u64 _next_generation = 1u;
        std::atomic<u64> _native_create_count{0u};
        std::atomic<u64> _ready_count{0u};
        std::atomic<u64> _failed_count{0u};
        std::atomic<u64> _new_request_count{0u};
        std::atomic<u64> _ready_hit_count{0u};
        std::atomic<u64> _pending_hit_count{0u};
        std::atomic<u64> _failed_hit_count{0u};
        std::atomic<u64> _active_native_create_count{0u};
        std::atomic<u64> _max_concurrent_native_create_count{0u};
        bool _shutting_down = false;
        PsoRecipeCache _recipe_cache;
        PsoPrewarmStats _prewarm_stats;
        mutable std::mutex _prewarm_lock;
        struct PendingPrewarm
        {
            PsoHandle _graphics;
            Ref<ComputeShader> _compute;
            ComputeShaderKernelId _kernel = kInvalidComputeShaderKernelId;
            ShaderVariantHash _variant = 0u;
        };
        Vector<PendingPrewarm> _pending_prewarm;
        Vector<PsoRecipeArtifact> _prewarm_recipes;
        std::size_t _prewarm_cursor = 0u;
        PsoPrewarmBudget _prewarm_budget;
        mutable std::mutex _shader_compiled_mutex;
        std::deque<ShaderCompiledInfo> _shader_compiled_queue;
        bool _shader_notifications_closed = false;
    };

}// namespace Ailu


#endif// !GFX_PIPELINE_STATE_H__
