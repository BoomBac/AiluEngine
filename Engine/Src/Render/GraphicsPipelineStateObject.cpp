#include "Render/GraphicsPipelineStateObject.h"
#include "Render/GraphicsContext.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "RHI/DX12/D3DGraphicsPipelineState.h"
#include "RHI/DX12/D3DShader.h"
#include "Render/Renderer.h"
#include "Render/RenderingStates.h"
#include "Render/Shader.h"
#include "pch.h"

namespace Ailu::Render
{
    GraphicsPipelineStateInitializer::GraphicsPipelineStateInitializer() = default;
#pragma region GraphicsPipelineStateObject
    //------------------------------------------------------------------------------GraphicsPipelineStateObject---------------------------------------------------------------------------------
    Ref<const GraphicsPsoRequest> GraphicsPipelineStateObject::BuildRequest(
        const GraphicsPipelineStateInitializer &initializer, u16 pass_index, ShaderVariantHash variant_hash)
    {
        if (Renderer::GetAPI() == RendererAPI::ERenderAPI::kDirectX12)
            return RHI::DX12::D3DGraphicsPipelineState::BuildRequest(initializer, pass_index, variant_hash);
        throw std::runtime_error("Unsupported graphics PSO backend");
    }

    Ref<GraphicsPipelineStateObject> GraphicsPipelineStateObject::Create(
        const GraphicsPipelineStateInitializer &initializer, u16 pass_index, ShaderVariantHash variant_hash)
    {
        return Create(BuildRequest(initializer, pass_index, variant_hash));
    }

    Ref<GraphicsPipelineStateObject> GraphicsPipelineStateObject::Create(const Ref<const GraphicsPsoRequest> &request)
    {
        if (request == nullptr) return nullptr;
        if (Renderer::GetAPI() != RendererAPI::ERenderAPI::kDirectX12 ||
            dynamic_cast<const RHI::DX12::D3DGraphicsPsoRequest *>(request.get()) == nullptr)
            throw std::invalid_argument("Graphics PSO request has the wrong backend");
        return AdoptGpuResource(new RHI::DX12::D3DGraphicsPipelineState(request));
    }

    GraphicsPipelineStateObject::GraphicsPipelineStateObject(const Ref<const GraphicsPsoRequest> &request)
        : _request(request), _state_desc(request->_state)
    {
        _name = request->_shader_name;
        _res_type = EGpuResType::kGraphicsPSO;
    }
    const String &GraphicsPipelineStateObject::SlotToName(u8 slot) const
    {
        const static String empty_str = {};
        if (_bind_res_name_lut.contains(slot)) return _bind_res_name_lut.at(slot);
        return empty_str;
    }
    const i16 GraphicsPipelineStateObject::NameToSlot(const String &name) const
    {
        if (_p_bind_res_desc_infos->contains(name)) return _p_bind_res_desc_infos->at(name)._bind_slot;
        return -1;
    }
    bool GraphicsPipelineStateObject::IsValidPipelineResource(const EBindResDescType &res_type, i16 slot) const
    {
        if (slot < 0) return false;
        EBindResDescType aka_type = res_type == EBindResDescType::kConstBufferRaw ? EBindResDescType::kConstBuffer : res_type;
        if (_bind_res_desc_type_lut.contains(slot))
        {
            auto range = _bind_res_desc_type_lut.equal_range(slot);
            for (auto it = range.first; it != range.second; ++it)
            {
                if (it->second == aka_type) return true;
            }
        }
        else
        {
            LOG_WARNING("PSO({}):ValidPipelineResource with slot {}", _name, slot);
        }
        return false;
    }
    bool GraphicsPipelineStateObject::IsValidPipelineResource(const EBindResDescType &res_type, const String &name) const
    { return IsValidPipelineResource(res_type, NameToSlot(name)); }

//------------------------------------------------------------------------------GraphicsPipelineStateObject---------------------------------------------------------------------------------
#pragma endregion

//------------------------------------------------------------------------------GraphicsPipelineStateMgr---------------------------------------------------------------------------------
#pragma region GraphicsPipelineStateMgr
    static GraphicsPipelineStateMgr *g_pPSOMgr = nullptr;
    GraphicsPipelineStateMgr::GraphicsPipelineStateMgr() {}
    GraphicsPipelineStateMgr::~GraphicsPipelineStateMgr() {}
    void GraphicsPipelineStateMgr::Init()
    {
        if (!g_pPSOMgr)
            g_pPSOMgr = AL_NEW_TAG(EMemoryTag::kRenderer, GraphicsPipelineStateMgr);
    }
    void GraphicsPipelineStateMgr::Shutdown()
    {
        AL_DELETE(g_pPSOMgr);
    }

    GraphicsPipelineStateMgr &GraphicsPipelineStateMgr::Get() { return *g_pPSOMgr; }

    namespace
    {
        void ValidatePsoHit(const GraphicsPsoRequest &cached, const GraphicsPsoRequest &requested)
        {
            if (cached._canonical_bytes != requested._canonical_bytes)
                throw std::runtime_error("Graphics PSO key collision: canonical descriptions differ");
        }
    }

    GraphicsPipelineStateObject *GraphicsPipelineStateMgr::FindReadyPSO(const GraphicsPsoRequest &request)
    {
        std::lock_guard lock(_pso_lock);
        const auto it = _pso_library.find(request._key);
        if (it == _pso_library.end()) return nullptr;
        ValidatePsoHit(*it->second->Request(), request);
        return it->second->IsReady() ? it->second.get() : nullptr;
    }
    void GraphicsPipelineStateMgr::BuildPSOCache()
    {
        LOG_MODULE_DEBUG(ELogModule::kRHI, "Begin initialize PSO cache...");
        TimeMgr::Get().Mark();
        const auto prewarm = [](const GraphicsPipelineStateInitializer &state, u16 pass_index)
        {
            if (auto request = GraphicsPipelineStateObject::BuildRequest(state, pass_index, 0))
                g_pPSOMgr->CreatePSO(request);
        };
        const auto get_valid_shader = [](const String &path)
        {
            auto *shader = ResourceMgr::Get().Get<Shader>(path);
            if (shader == nullptr || shader->PassCount() == 0)
            {
                LOG_ERROR("PSO cache skipped invalid shader {}", path);
                return static_cast<Shader *>(nullptr);
            }
            return shader;
        };

        Shader *shader = get_valid_shader("Shaders/hlsl/defered_standard_lit.alasset");
        if (shader == nullptr)
            return;
        auto pso_desc = GraphicsPipelineStateInitializer::GetNormalOpaquePSODesc();
        pso_desc._input_layout = shader->PipelineInputLayout();
        pso_desc._p_vertex_shader = shader;
        pso_desc._p_pixel_shader = shader;
        pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR16G16_FLOAT, EALGFormat::kALGFormatR8G8B8A8_UNORM,
                                                EALGFormat::kALGFormatR8G8B8A8_UNORM, EALGFormat::kALGFormatR16G16_FLOAT,
                                                EALGFormat::kALGFormatR16G16B16A16_FLOAT},
                                               EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT};
        pso_desc._depth_stencil_state = shader->PipelineDepthStencilState();
        prewarm(pso_desc, 0);

        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/deferred_lighting.alasset");
        if (shader == nullptr)
            return;
        pso_desc = GraphicsPipelineStateInitializer::GetNormalOpaquePSODesc();
        pso_desc._input_layout = shader->PipelineInputLayout();
        pso_desc._p_vertex_shader = shader;
        pso_desc._p_pixel_shader = shader;
        pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT};
        pso_desc._depth_stencil_state = shader->PipelineDepthStencilState();
        prewarm(pso_desc, 0);

        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/blit.alasset");
        if (shader == nullptr)
            return;
        for (i16 i = 0; i < shader->PassCount(); i++)
        {
            pso_desc = GraphicsPipelineStateInitializer::GetNormalOpaquePSODesc();
            pso_desc._input_layout = shader->PipelineInputLayout(i);
            pso_desc._p_vertex_shader = shader;
            pso_desc._p_pixel_shader = shader;
            pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatUNKOWN};
            pso_desc._depth_stencil_state = TStaticDepthStencilState<false, ECompareFunc::kAlways>::GetRHI();
            prewarm(pso_desc, i);
        }


        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/wireframe.alasset");
        if (shader == nullptr)
            return;
        pso_desc._p_vertex_shader = shader;
        pso_desc._p_pixel_shader = shader;
        pso_desc._depth_stencil_state = TStaticDepthStencilState<false, ECompareFunc::kLessEqual>::GetRHI();
        pso_desc._raster_state = TStaticRasterizerState<ECullMode::kBack, EFillMode::kWireframe>::GetRHI();
        pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT};
        prewarm(pso_desc, 0);

        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/cubemap_gen.alasset");
        if (shader == nullptr)
            return;
        pso_desc._input_layout = shader->PipelineInputLayout();
        pso_desc._blend_state = shader->PipelineBlendState();
        pso_desc._raster_state = shader->PipelineRasterizerState();
        pso_desc._depth_stencil_state = shader->PipelineDepthStencilState();
        pso_desc._topology = shader->PipelineTopology();
        pso_desc._p_pixel_shader = shader;
        pso_desc._p_vertex_shader = shader;
        pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatUNKOWN};
        prewarm(pso_desc, 0);

        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/filter_irradiance.alasset");
        if (shader == nullptr)
            return;
        for (i16 i = 0; i < shader->PassCount(); i++)
        {
            pso_desc._input_layout = shader->PipelineInputLayout(i);
            pso_desc._blend_state = shader->PipelineBlendState(i);
            pso_desc._raster_state = shader->PipelineRasterizerState(i);
            pso_desc._depth_stencil_state = shader->PipelineDepthStencilState(i);
            pso_desc._topology = shader->PipelineTopology(i);
            pso_desc._p_pixel_shader = shader;
            pso_desc._p_vertex_shader = shader;
            pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatUNKOWN};
            prewarm(pso_desc, i);
        }

        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/debug.alasset");
        if (shader == nullptr)
            return;
        for (i16 i = 0; i < shader->PassCount(); i++)
        {
            pso_desc._input_layout = shader->PipelineInputLayout(i);
            pso_desc._blend_state = shader->PipelineBlendState(i);
            pso_desc._raster_state = shader->PipelineRasterizerState(i);
            pso_desc._depth_stencil_state = shader->PipelineDepthStencilState(i);
            pso_desc._topology = shader->PipelineTopology(i);
            pso_desc._p_pixel_shader = shader;
            pso_desc._p_vertex_shader = shader;
            pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT};
            prewarm(pso_desc, i);
        }
        pso_desc = GraphicsPipelineStateInitializer{};
        shader = get_valid_shader("Shaders/hlsl/forwardlit.alasset");
        if (shader == nullptr)
            return;
        for (i16 i = 0; i < shader->PassCount(); i++)
        {
            pso_desc._input_layout = shader->PipelineInputLayout(i);
            pso_desc._blend_state = shader->PipelineBlendState(i);
            pso_desc._raster_state = shader->PipelineRasterizerState(i);
            pso_desc._depth_stencil_state = shader->PipelineDepthStencilState(i);
            pso_desc._topology = shader->PipelineTopology(i);
            pso_desc._p_pixel_shader = shader;
            pso_desc._p_vertex_shader = shader;
            pso_desc._rt_state = RenderTargetState{{EALGFormat::kALGFormatR11G11B10_FLOAT}, EALGFormat::kALGFormatD32_FLOAT_S8X24_UINT};
            prewarm(pso_desc, i);
        }

        LOG_MODULE_DEBUG(ELogModule::kRHI, "Initialize PSO cache done after {}ms!", TimeMgr::Get().GetElapsedSinceLastMark());
    }

    void GraphicsPipelineStateMgr::ProcessPendingShaderCompiles()
    {
        u32 compiled_shader_num = 0;
        while (!_shader_compiled_queue.Empty())
        {
            if (auto info = _shader_compiled_queue.Pop(); info.has_value())
            {
                ProcessCompiledShader(info.value());
                ++compiled_shader_num;
            }
        }
        if (compiled_shader_num != 0) LOG_INFO("Compiled {} shaders!", compiled_shader_num);
    }

    GraphicsPipelineStateObject *GraphicsPipelineStateMgr::AddPSO(Ref<GraphicsPipelineStateObject> pso)
    {
        if (pso == nullptr || !pso->IsReady())
            throw std::invalid_argument("Only ready graphics PSOs can enter the runtime cache");
        std::lock_guard lock(g_pPSOMgr->_pso_lock);
        const auto key = pso->Hash();
        const auto [it, inserted] = g_pPSOMgr->_pso_library.try_emplace(key, pso);
        if (!inserted) ValidatePsoHit(*it->second->Request(), *pso->Request());
        // Never replace a published pointer: recordings may still refer to that immutable version.
        return it->second.get();
    }

    void GraphicsPipelineStateMgr::ProcessCompiledShader(const ShaderCompiledInfo &info)
    {
        const auto snapshot = static_cast<RHI::DX12::D3DShader *>(info._shader)->CaptureGraphicsSnapshot(
            info._pass_index, info._variant_hash);
        if (snapshot == nullptr) return;
        Vector<GraphicsPipelineStateInitializer> states;
        {
            std::lock_guard lock(_pso_lock);
            for (const auto &[key, pso] : _pso_library)
            {
                const auto &request = *pso->Request();
                if (request._shader_id == info._shader->ID() && request._pixel_shader_id == request._shader_id &&
                    request._pass_name == snapshot->_pass_name && request._variant_hash == info._variant_hash)
                    states.push_back(request._state);
            }
        }
        GraphicsPipelineStateInitializer defaults;
        defaults._blend_state = snapshot->_blend_state;
        defaults._raster_state = snapshot->_raster_state;
        defaults._depth_stencil_state = snapshot->_depth_stencil_state;
        states.push_back(std::move(defaults));
        for (auto &state : states)
        {
            state._p_vertex_shader = state._p_pixel_shader = info._shader;
            state._topology = snapshot->_topology;
            if (auto request = GraphicsPipelineStateObject::BuildRequest(state, info._pass_index, info._variant_hash))
                CreatePSO(request);
        }
    }

    GraphicsPipelineStateObject *GraphicsPipelineStateMgr::CreatePSO(const Ref<const GraphicsPsoRequest> &request)
    {
        if (request == nullptr) return nullptr;
        if (auto *pso = FindReadyPSO(*request)) return pso;
        try
        {
            auto pso = GraphicsPipelineStateObject::Create(request);
            g_pGfxContext->CreateResourceSync(pso.get());
            return AddPSO(std::move(pso));
        }
        catch (const std::exception &error)
        {
            LOG_ERROR("Graphics PSO creation failed shader={} pass={} variant={}: {}", request->_shader_name,
                      request->_pass_index, request->_variant_hash, error.what());
            return nullptr;
        }
    }

    void CommandRecordingContext::Clear()
    {
        _render_target_state = RenderTargetState{};
        _blend_state = BlendState{};
        _raster_state = RasterizerState{};
        _depth_stencil_state = DepthStencilState{};
        _current_key = {};
        _current_request.reset();
        _hash_shader = 0;
        _hash_input_layout = 0;
        _shader_revision = 0;
        _current_pso = nullptr;
        MarkPSODirty();
        _current_shader = nullptr;
        _current_pass_index = 0;
        _current_variant_hash = 0;
        _resolved_bind_res.clear();
        _rendering_states_data = {};
        _stencil_ref = 0;
        _current_topology = ETopology::kTriangle;
    }

    GraphicsPipelineStateObject *CommandRecordingContext::FindMatchPSO()
    {
        ++_rendering_states_data.PsoLookupCount;
        if (_current_shader == nullptr)
        {
            ++_rendering_states_data.PsoCacheMissCount;
            return nullptr;
        }
        const auto snapshot = static_cast<RHI::DX12::D3DShader *>(_current_shader)->CaptureGraphicsSnapshot(
            _current_pass_index, _current_variant_hash);
        const u64 revision = snapshot != nullptr ? snapshot->_revision : 0;
        if (revision != _shader_revision)
        {
            _shader_revision = revision;
            MarkPSODirty(FrameDebugger::EPsoDirtyReason::kShaderChanged);
        }
        if (!_is_pso_dirty && _current_pso != nullptr && _current_pso->IsReady())
        {
            ++_rendering_states_data.PsoCacheHitCount;
            return _current_pso;
        }
        ++_rendering_states_data.GfxPsoDirtyCount;
        GraphicsPipelineStateInitializer state;
        state._p_vertex_shader = state._p_pixel_shader = _current_shader;
        state._blend_state = _blend_state;
        state._raster_state = _raster_state;
        state._depth_stencil_state = _depth_stencil_state;
        state._topology = _current_topology;
        state._rt_state = _render_target_state;
        _current_request = GraphicsPipelineStateObject::BuildRequest(state, _current_pass_index, _current_variant_hash);
        _current_pso = nullptr;
        if (_current_request != nullptr)
        {
            _current_key = _current_request->_key;
            _shader_revision = _current_request->_shader_revision;
            _current_pso = GraphicsPipelineStateMgr::Get().FindReadyPSO(*_current_request);
        }
        if (_current_pso != nullptr)
            ++_rendering_states_data.PsoCacheHitCount;
        else
        {
            ++_rendering_states_data.PsoCacheMissCount;
            ++s_pso_miss_count;
            if (!_pso_creation_attempted && _current_request != nullptr)
            {
                _current_pso = GraphicsPipelineStateMgr::Get().CreatePSO(_current_request);
                _pso_creation_attempted = true;
            }
        }
        _is_pso_dirty = _current_pso == nullptr;
        return _current_pso;
    }

    void CommandRecordingContext::ConfigureShader(Shader *shader, u16 pass_index, ShaderVariantHash variant_hash,
                                                  const u64 &shader_hash)
    {
        if (shader_hash == _hash_shader && shader == _current_shader && pass_index == _current_pass_index &&
            variant_hash == _current_variant_hash) return;
        auto reason = FrameDebugger::EPsoDirtyReason::kNone;
        if (shader_hash != _hash_shader || shader != _current_shader)
            reason = reason | FrameDebugger::EPsoDirtyReason::kShaderChanged;
        if (pass_index != _current_pass_index) reason = reason | FrameDebugger::EPsoDirtyReason::kShaderPassChanged;
        if (variant_hash != _current_variant_hash) reason = reason | FrameDebugger::EPsoDirtyReason::kShaderVariantChanged;
        _hash_shader = shader_hash;
        _current_shader = shader;
        _current_pass_index = pass_index;
        _current_variant_hash = variant_hash;
        MarkPSODirty(reason);
    }

    void CommandRecordingContext::ConfigureShader(Shader *shader, const u64 &shader_hash)
    {
        ConfigureShader(shader, _current_pass_index, _current_variant_hash, shader_hash);
    }

    void CommandRecordingContext::ConfigureVertexInputLayout(const u8 &hash)
    {
        if (hash == _hash_input_layout) return;
        _hash_input_layout = hash;
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kVertexLayoutChanged);
    }

    void CommandRecordingContext::ConfigureTopology(ETopology topology)
    {
        if (topology == _current_topology) return;
        _current_topology = topology;
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kTopologyChanged);
    }

    void CommandRecordingContext::ConfigureBlendState(const u8 &hash)
    {
        if (hash == _blend_state.Hash()) return;
        _blend_state = BlendState::_s_hash_obj.Get(hash);
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kBlendStateChanged);
    }

    void CommandRecordingContext::ConfigureRasterizerState(const u8 &hash)
    {
        if (hash == _raster_state.Hash()) return;
        _raster_state = RasterizerState::_s_hash_obj.Get(hash);
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kRasterizerStateChanged);
    }

    void CommandRecordingContext::ConfigureDepthStencilState(const u8 &hash)
    {
        if (hash == _depth_stencil_state.Hash()) return;
        _depth_stencil_state = DepthStencilState::_s_hash_obj.Get(hash);
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kDepthStencilStateChanged);
    }

    void CommandRecordingContext::SetRenderTargetState(EALGFormat color_format, EALGFormat depth_format, u8 color_rt_id)
    {
        if (color_rt_id >= 8) throw std::out_of_range("Graphics render target slot");
        const u8 count = color_format == EALGFormat::kALGFormatUNKOWN ? 0 : static_cast<u8>(color_rt_id + 1);
        if (_render_target_state._color_rt[color_rt_id] == color_format &&
            _render_target_state._color_rt_num == count && _render_target_state._depth_rt == depth_format) return;
        _render_target_state._color_rt[color_rt_id] = color_format;
        _render_target_state._color_rt_num = count;
        _render_target_state._depth_rt = depth_format;
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kRenderTargetStateChanged);
    }

    void CommandRecordingContext::SetRenderTargetState(EALGFormat color_format, u8 color_rt_id)
    {
        SetRenderTargetState(color_format, _render_target_state._depth_rt, color_rt_id);
    }

    void CommandRecordingContext::ResetRenderTargetState()
    {
        if (_render_target_state._color_rt_num == 0 &&
            _render_target_state._depth_rt == EALGFormat::kALGFormatUNKOWN) return;
        _render_target_state._color_rt_num = 0;
        for (auto &format : _render_target_state._color_rt) format = EALGFormat::kALGFormatUNKOWN;
        _render_target_state._depth_rt = EALGFormat::kALGFormatUNKOWN;
        MarkPSODirty(FrameDebugger::EPsoDirtyReason::kRenderTargetStateChanged);
    }
#pragma endregion

    //------------------------------------------------------------------------------GraphicsPipelineStateMgr---------------------------------------------------------------------------------
}// namespace Ailu::Render
