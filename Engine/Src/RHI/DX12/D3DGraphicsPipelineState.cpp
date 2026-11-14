#include "RHI/DX12/D3DFormat.h"
#include "RHI/DX12/D3DGraphicsPipelineState.h"
#include "RHI/DX12/D3DPipelineDesc.h"
#include "Framework/Common/ResourceMgr.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DShader.h"
#include "RHI/DX12/dxhelper.h"
#include "Render/RenderingStates.h"
#include "Framework/Common/EngineConfig.h"
#include <chrono>
#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureWriter.h"
#endif
#include "pch.h"
using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{
    namespace
    {
        GraphicsPsoKeyDesc DescribeNativePso(const D3DGraphicsPsoRequest &request,
                                            const D3D12_GRAPHICS_PIPELINE_STATE_DESC &native, bool verify_content)
        {
            AL_ASSERT(native.HS.BytecodeLength == 0 && native.DS.BytecodeLength == 0);
            AL_ASSERT(native.StreamOutput.NumEntries == 0 && native.StreamOutput.NumStrides == 0);
            AL_ASSERT(native.StreamOutput.RasterizedStream == 0);
            AL_ASSERT(native.pRootSignature == request._vertex->_root_signature.Get());
            GraphicsPsoKeyDesc desc;
            const auto stage_digest = [verify_content](const D3D12_SHADER_BYTECODE &stage, const PsoKey &cached)
            {
                return verify_content ? HashPsoBytes({static_cast<const u8 *>(stage.pShaderBytecode),
                                                       stage.BytecodeLength}) : cached;
            };
            desc._vertex_shader = stage_digest(native.VS, request._vertex->_content._vertex_shader);
            desc._pixel_shader = stage_digest(native.PS, request._pixel->_content._pixel_shader);
            desc._geometry_shader = stage_digest(native.GS, request._pixel->_content._geometry_shader);
            desc._has_pixel_shader = native.PS.BytecodeLength != 0;
            desc._has_geometry_shader = native.GS.BytecodeLength != 0;
            desc._root_signature = request._vertex->_content._root_signature;
            desc._binding_layout = request._vertex->_content._binding_layout;
            for (u32 index = 0; index < native.InputLayout.NumElements; ++index)
            {
                const auto &element = native.InputLayout.pInputElementDescs[index];
                desc._input_layout.push_back({element.SemanticName, element.SemanticIndex,
                    static_cast<u32>(element.Format), element.InputSlot, element.AlignedByteOffset,
                    static_cast<u32>(element.InputSlotClass), element.InstanceDataStepRate});
            }
            desc._alpha_to_coverage_enable = native.BlendState.AlphaToCoverageEnable != FALSE;
            desc._independent_blend_enable = native.BlendState.IndependentBlendEnable != FALSE;
            for (u32 index = 0; index < 8; ++index)
            {
                const auto &blend = native.BlendState.RenderTarget[index];
                desc._blend[index] = {blend.BlendEnable != FALSE, blend.LogicOpEnable != FALSE,
                    static_cast<u32>(blend.SrcBlend), static_cast<u32>(blend.DestBlend),
                    static_cast<u32>(blend.BlendOp),
                    static_cast<u32>(blend.SrcBlendAlpha), static_cast<u32>(blend.DestBlendAlpha),
                    static_cast<u32>(blend.BlendOpAlpha), static_cast<u32>(blend.LogicOp), blend.RenderTargetWriteMask};
            }
            const auto &raster = native.RasterizerState;
            desc._rasterizer = {static_cast<u32>(raster.FillMode), static_cast<u32>(raster.CullMode),
                raster.FrontCounterClockwise != FALSE, raster.DepthBias, raster.DepthBiasClamp,
                raster.SlopeScaledDepthBias, raster.DepthClipEnable != FALSE, raster.MultisampleEnable != FALSE,
                raster.AntialiasedLineEnable != FALSE, raster.ForcedSampleCount,
                static_cast<u32>(raster.ConservativeRaster)};
            const auto stencil_face = [](const D3D12_DEPTH_STENCILOP_DESC &face)
            {
                return PsoStencilFace{static_cast<u32>(face.StencilFailOp), static_cast<u32>(face.StencilDepthFailOp),
                                      static_cast<u32>(face.StencilPassOp), static_cast<u32>(face.StencilFunc)};
            };
            const auto &depth = native.DepthStencilState;
            desc._depth_stencil = {depth.DepthEnable != FALSE, static_cast<u32>(depth.DepthWriteMask),
                static_cast<u32>(depth.DepthFunc), depth.StencilEnable != FALSE, depth.StencilReadMask,
                depth.StencilWriteMask, stencil_face(depth.FrontFace), stencil_face(depth.BackFace)};
            desc._sample_mask = native.SampleMask;
            desc._strip_cut_value = static_cast<u32>(native.IBStripCutValue);
            desc._topology_type = static_cast<u32>(native.PrimitiveTopologyType);
            desc._render_target_count = native.NumRenderTargets;
            for (u32 index = 0; index < native.NumRenderTargets; ++index)
                desc._render_target_formats[index] = static_cast<u32>(native.RTVFormats[index]);
            desc._depth_stencil_format = static_cast<u32>(native.DSVFormat);
            desc._sample_count = native.SampleDesc.Count;
            desc._sample_quality = native.SampleDesc.Quality;
            desc._node_mask = native.NodeMask;
            desc._flags = static_cast<u32>(native.Flags);
            return desc;
        }

        PsoKey HashGraphicsArtifactIdentity(const D3DGraphicsShaderSnapshot &vertex,
                                            const D3DGraphicsShaderSnapshot &pixel)
        {
            std::vector<std::uint8_t> bytes;
            const auto append_u64 = [&bytes](std::uint64_t value)
            {
                for (unsigned shift = 0; shift < 64; shift += 8)
                    bytes.push_back(static_cast<std::uint8_t>(value >> shift));
            };
            const auto append_key = [&append_u64](const PsoKey &key)
            {
                append_u64(key._low);
                append_u64(key._high);
            };
            append_key(vertex._content._vertex_shader);
            append_key(pixel._content._pixel_shader);
            append_key(pixel._content._geometry_shader);
            append_key(vertex._content._root_signature);
            append_key(vertex._content._binding_layout);
            bytes.push_back(vertex._content._has_pixel_shader);
            bytes.push_back(vertex._content._has_geometry_shader);
            return HashPsoBytes(bytes);
        }
    }

    Ref<const GraphicsPsoRequest> D3DGraphicsPipelineState::BuildRequest(
        const GraphicsPipelineStateInitializer &initializer, u16 pass_index, ShaderVariantHash variant_hash,
        Ref<const D3DGraphicsShaderSnapshot> snapshot, const RHI::GraphicsPipelineDesc *pipeline_desc) try
    {
        if (initializer._p_vertex_shader == nullptr || initializer._p_pixel_shader == nullptr) return nullptr;
        auto request = MakeRef<D3DGraphicsPsoRequest>();
        request->_vertex = snapshot != nullptr ? std::move(snapshot) :
            static_cast<D3DShader *>(initializer._p_vertex_shader)->CaptureGraphicsSnapshot(pass_index, variant_hash);
        request->_pixel = initializer._p_vertex_shader == initializer._p_pixel_shader ? request->_vertex :
            static_cast<D3DShader *>(initializer._p_pixel_shader)->CaptureGraphicsSnapshot(pass_index, variant_hash);
        if (request->_vertex == nullptr || request->_pixel == nullptr) return nullptr;
        if (request->_vertex->_content._root_signature != request->_pixel->_content._root_signature ||
            request->_vertex->_content._binding_layout != request->_pixel->_content._binding_layout)
            throw std::invalid_argument("Graphics shader snapshots have incompatible root signature or binding-layout content");
        if (initializer._rt_state._color_rt_num > 8)
            throw std::invalid_argument("Graphics PSO has too many render targets");
        request->_state = initializer;
        request->_state._input_layout = request->_vertex->_vertex_layout;
        auto reflected_desc = AdaptLegacyGraphicsPipelineDesc(request->_state);
        reflected_desc._layout = BuildResourceBindingLayout(request->_vertex->_bindings);
        const auto add_stage = [&reflected_desc](RHI::EShaderStage stage, const PsoKey &key, u64 revision)
        { reflected_desc._shaders.push_back({stage, key._low, key._high, revision}); };
        add_stage(RHI::EShaderStage::kVertex, request->_vertex->_content._vertex_shader, request->_vertex->_revision);
        if (request->_pixel->_pixel_shader != nullptr)
            add_stage(RHI::EShaderStage::kPixel, request->_pixel->_content._pixel_shader, request->_pixel->_revision);
        if (request->_pixel->_geometry_shader != nullptr)
            add_stage(RHI::EShaderStage::kGeometry, request->_pixel->_content._geometry_shader, request->_pixel->_revision);
        request->_pipeline_desc = pipeline_desc ? *pipeline_desc : reflected_desc;
        if (const char *error = RHI::ValidatePipelineDesc(request->_pipeline_desc)) throw std::invalid_argument(error);
        request->_pipeline_desc = RHI::NormalizePipelineDesc(std::move(request->_pipeline_desc));
        if (pipeline_desc)
        {
            reflected_desc = RHI::NormalizePipelineDesc(std::move(reflected_desc));
            if (!RHI::CanonicalBindingLayoutEqual(request->_pipeline_desc._layout, reflected_desc._layout) ||
                request->_pipeline_desc._shaders.size() != reflected_desc._shaders.size())
                throw std::invalid_argument("Explicit pipeline layout/stages do not match retained shader snapshots");
            for (std::size_t index = 0; index < reflected_desc._shaders.size(); ++index)
            {
                const auto &declared = request->_pipeline_desc._shaders[index];
                const auto &actual = reflected_desc._shaders[index];
                if (declared._stage != actual._stage || declared._fingerprint_low != actual._fingerprint_low ||
                    declared._fingerprint_high != actual._fingerprint_high || (declared._revision != 0 && declared._revision != actual._revision))
                    throw std::invalid_argument("Explicit pipeline shader identity does not match retained bytecode");
            }
        }
        request->_shader_id = initializer._p_vertex_shader->ID();
        request->_pixel_shader_id = initializer._p_pixel_shader->ID();
        request->_shader_name = initializer._p_vertex_shader->Name();
        request->_shader_uri = ResourceMgr::Get().GetAssetPath(initializer._p_vertex_shader);
        request->_pass_name = request->_vertex->_pass_name;
        request->_shader_revision = request->_vertex->_revision;
        request->_pass_index = pass_index;
        request->_variant_hash = variant_hash;
        request->_artifact_fingerprint = HashGraphicsArtifactIdentity(*request->_vertex, *request->_pixel);
        request->_variant_keywords.assign(request->_vertex->_keywords.begin(), request->_vertex->_keywords.end());
        // Immutable native payload owns its Shader snapshots; no borrowed Shader pointers survive construction.
        request->_state._p_vertex_shader = nullptr;
        request->_state._p_pixel_shader = nullptr;
        auto &native = request->_native;
        native.pRootSignature = request->_vertex->_root_signature.Get();
        native.VS = CD3DX12_SHADER_BYTECODE(request->_vertex->_vertex_shader.Get());
        native.PS = request->_pixel->_pixel_shader == nullptr ? D3D12_SHADER_BYTECODE{} :
            CD3DX12_SHADER_BYTECODE(request->_pixel->_pixel_shader.Get());
        native.GS = request->_pixel->_geometry_shader == nullptr ? D3D12_SHADER_BYTECODE{} :
            CD3DX12_SHADER_BYTECODE(request->_pixel->_geometry_shader.Get());
        ConvertGraphicsPipelineDesc(request->_pipeline_desc, native, request->_input_elements);
        request->_description = DescribeNativePso(*request, native, false);
        request->_canonical_bytes = SerializeCanonicalGraphicsPsoKeyDesc(request->_description);
        request->_key = HashPsoBytes(request->_canonical_bytes);
        return request;
    }
    catch (const std::invalid_argument &error)
    {
        const auto &depth = initializer._depth_stencil_state;
        throw std::invalid_argument(std::format(
            "Graphics pipeline shader={} pixel_shader={} pass={} variant={} colors={} color0={} depth={} write={} compare={} stencil={} explicit={}: {}",
            initializer._p_vertex_shader ? initializer._p_vertex_shader->Name() : "<null>",
            initializer._p_pixel_shader ? initializer._p_pixel_shader->Name() : "<null>", pass_index, variant_hash,
            initializer._rt_state._color_rt_num, static_cast<u32>(initializer._rt_state._color_rt[0]),
            static_cast<u32>(initializer._rt_state._depth_rt), depth._b_depth_write, static_cast<u32>(depth._depth_test_func),
            depth._b_front_stencil, pipeline_desc != nullptr, error.what()));
    }

    D3DGraphicsPipelineState::D3DGraphicsPipelineState(const Ref<const GraphicsPsoRequest> &request)
        : GraphicsPipelineStateObject(request) {}

    D3DGraphicsPipelineState::~D3DGraphicsPipelineState()
    {
        LOG_DEBUG("Destory gpso {}", _name);
    }

    void D3DGraphicsPipelineState::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        const auto &request = static_cast<const D3DGraphicsPsoRequest &>(*_request);
        if (const auto *upload = dynamic_cast<UploadParamsGPSO *>(params); upload != nullptr)
        {
            AL_ASSERT(upload->_pass_index == request._pass_index && upload->_variant_hash == request._variant_hash);
        }
        _d3d_pso_desc = request._native;
#ifdef _DEBUG
        const auto actual = SerializeCanonicalGraphicsPsoKeyDesc(DescribeNativePso(request, _d3d_pso_desc, true));
        AL_ASSERT(actual == request._canonical_bytes && HashPsoBytes(actual) == Hash());
#endif
        _p_bind_res_desc_infos = &request._vertex->_bindings;
        _null_buffer_types.fill(ENullBufferType::kUnsupported);
        for (const auto &[name, type] : request._vertex->_null_buffer_types)
        {
            const auto binding = _p_bind_res_desc_infos->find(name);
            if (binding != _p_bind_res_desc_infos->end() && binding->second._bind_slot < _null_buffer_types.size())
                _null_buffer_types[binding->second._bind_slot] = type;
        }
        static constexpr const char *kGlobalDescriptorNames[]{
            "g_material_samplers", "g_bindless_texture2d", "g_bindless_buffer",
            "g_bindless_rw_texture2d", "g_bindless_rw_buffer"};
        for (u32 index = 0u; index < _global_descriptor_slots.size(); ++index)
        {
            const auto it = _p_bind_res_desc_infos->find(kGlobalDescriptorNames[index]);
            _global_descriptor_slots[index] = it == _p_bind_res_desc_infos->end() ? -1 : it->second._bind_slot;
        }
        _bind_res_desc_type_lut.clear();
        _bind_res_name_lut.clear();
        for (const auto &[name, binding] : *_p_bind_res_desc_infos)
        {
            _bind_res_desc_type_lut.emplace(static_cast<i16>(binding._bind_slot), binding._res_type);
            _bind_res_name_lut.emplace(binding._bind_slot, name);
        }
        _per_frame_cbuf_bind_slot = 255u;
        if (const auto it = _p_bind_res_desc_infos->find(RenderConstants::kCBufNamePerScene);
            it != _p_bind_res_desc_infos->end())
            _per_frame_cbuf_bind_slot = it->second._bind_slot;
        _p_sig = request._vertex->_root_signature;
        auto &context = static_cast<D3DContext &>(*ctx);
        ComPtr<ID3D12Device> device = context.GetDevice();
        auto *cache = context.GetPipelineCache();
        auto owned_request = std::static_pointer_cast<const D3DGraphicsPsoRequest>(_request);
        const bool asynchronous = context.IsAsyncPsoCompilationEnabled();
        _pso_future = context.GetPsoCompiler().Submit(EPsoCompileType::kGraphics, [device, cache, owned_request]
        {
            const auto begin = std::chrono::steady_clock::now();
            ComPtr<ID3D12PipelineState> pso;
            const auto &request = *owned_request;
            const bool hit = cache != nullptr && cache->TryLoadGraphics(request._key, request._native, pso.GetAddressOf());
            const HRESULT result = hit ? S_OK : device->CreateGraphicsPipelineState(&request._native, IID_PPV_ARGS(&pso));
            if (SUCCEEDED(result) && !hit && cache != nullptr) 
                cache->StoreGraphics(request._key, pso.Get());
            /*
            LOG_INFO("[PsoCompile] Graphics shader={} pass={} variant={} source={} hr={} ms={}",
                     request._shader_name, request._pass_index, request._variant_hash, hit ? "driver_cache" : "native",
                     static_cast<u32>(result), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
            */
            ThrowIfFailed(result);
            pso->SetName(ToWChar(std::format("{}_{}_{}", request._shader_name, request._pass_index, request._variant_hash)).c_str());
            return pso;
        }, asynchronous);
        if (!asynchronous) _pso_future.Get();
        _defines = request._vertex->_keywords;
        _pass_name = request._pass_name;
        const auto debug_name = ToWChar(std::format("{}_{}_{}", request._shader_name,
                                                   request._pass_index, request._variant_hash));
        _p_sig->SetName(debug_name.c_str());
    }
    void D3DGraphicsPipelineState::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams& params)
    {
        if (!IsReady())
        {
            LOG_ERROR("PipelineState must be build before it been bind!");
            return;
        }
        auto d3dcmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        auto native_cmd = d3dcmd->NativeCmdList();
        const bool is_same_pso = d3dcmd->IsGraphicsPSOActive(this);
        auto& recording_ctx = d3dcmd->RecordingContext();
        const bool is_root_signature_changed = d3dcmd->SetGraphicsRootSignature(_p_sig.Get());
        const bool is_pso_changed = d3dcmd->SetGraphicsPipelineState(this, _pso_future.Get().Get());
        // List/strip are IA command state; wrappers sharing one native topology-family key must not capture the first request's IA mode.
        d3dcmd->SetPrimitiveTopology(ToD3DPrimitiveTopology(recording_ctx._current_primitive_topology));
        if (_d3d_pso_desc.DepthStencilState.StencilEnable)
            d3dcmd->SetStencilReference(recording_ctx._stencil_ref);
        if (is_pso_changed)
        {
            recording_ctx.RenderingStatesData().GfxPsoBindCount++;
        }
#if AILU_ENABLE_FRAME_DEBUGGER
        auto *capture_writer = rhi_cmd->CaptureWriter();
        if (capture_writer && is_root_signature_changed)
        {
            auto &cap_cache = capture_writer->StateCache();
            cap_cache._root_signature_invalidated_slot_mask = cap_cache._valid_slot_mask;
            cap_cache._valid_slot_mask = 0u;
            cap_cache._pso_ever_bound = false;
        }
        if (capture_writer)
            capture_writer->StateCache()._pso_ever_bound = true;
#endif
        if (_global_descriptor_slots[0] >= 0)
        {
            d3dcmd->SetDescriptorHeap(D3DDescriptorMgr::Get().GetBindHeap(), 1024u);
            d3dcmd->SetGraphicsRootDescriptorTable(static_cast<u16>(_global_descriptor_slots[0]),
                                                  D3DDescriptorMgr::Get().GetSamplerTable());
        }
        u32 resolved_slot_mask = 0u;
        const auto bind_global_table = [&](i16 slot, D3D12_GPU_DESCRIPTOR_HANDLE handle)
        {
            if (slot < 0)
                return;
            d3dcmd->SetDescriptorHeap(D3DDescriptorMgr::Get().GetBindHeap(), 1024u);
            d3dcmd->SetGraphicsRootDescriptorTable(static_cast<u16>(slot), handle);
            resolved_slot_mask |= 1u << slot;
        };
        auto &descriptor_mgr = D3DDescriptorMgr::Get();
        bind_global_table(_global_descriptor_slots[1], descriptor_mgr.GetBindlessSRVBaseGpuHandle());
        bind_global_table(_global_descriptor_slots[2], descriptor_mgr.GetBindlessSRVBaseGpuHandle());
        bind_global_table(_global_descriptor_slots[3], descriptor_mgr.GetBindlessUAVBaseGpuHandle());
        bind_global_table(_global_descriptor_slots[4], descriptor_mgr.GetBindlessUAVBaseGpuHandle());
        for (auto& res : recording_ctx.ResolvedBindResources())
        {
            const u16 slot = res._slot;
            if (slot >= 32u)
                continue;
            resolved_slot_mask |= 1u << slot;
#if AILU_ENABLE_FRAME_DEBUGGER
            if (capture_writer)
            {
                auto cap_type = Render::FrameDebugger::ECaptureObjectType::kUnknown;
                switch (res._res_type) {
                case EBindResDescType::kConstBuffer: case EBindResDescType::kConstBufferRaw: cap_type = Render::FrameDebugger::ECaptureObjectType::kConstantBuffer; break;
                case EBindResDescType::kTexture2D: case EBindResDescType::kTexture2DArray: case EBindResDescType::kCubeMap:
                case EBindResDescType::kUAVTexture2D: case EBindResDescType::kTexture3D: case EBindResDescType::kRWTexture3D:
                    cap_type = Render::FrameDebugger::ECaptureObjectType::kTexture; break;
                case EBindResDescType::kBuffer: case EBindResDescType::kRWBuffer: cap_type = Render::FrameDebugger::ECaptureObjectType::kBuffer; break;
                default: break;
                }
                Render::FrameDebugger::PipelineBindingKey key;
                const String resource_name = res._p_resource != nullptr ? res._p_resource->Name() : String{};
                key._resource_id = capture_writer->RegisterObject(res._p_resource, cap_type, capture_writer->InternString(resource_name));
                key._resource_type = (u32)res._res_type;
                key._gpu_handle = res._addi_info._gpu_handle;
                key._native_resource = (u64)res._addi_info._native_res_ptr;
                key._view_index = res._addi_info._view_index;
                key._sub_resource = res._addi_info._sub_res;
                key._slot = slot;
                key._descriptor_heap_id = d3dcmd->GetDescriptorHeapId();

                auto &cap_cache = capture_writer->StateCache();
                Render::FrameDebugger::PipelineBindingCapture binding_cap;
                binding_cap._slot = slot;
                binding_cap._source = (u8)Render::FrameDebugger::EBindingSource::kUnknown;
                if (res._priority == PipelineResource::kPriorityGlobal)
                    binding_cap._source = (u8)Render::FrameDebugger::EBindingSource::kGlobal;
                else if (res._priority == PipelineResource::kPriorityCmd)
                    binding_cap._source = (u8)Render::FrameDebugger::EBindingSource::kCommand;
                else if (res._priority == PipelineResource::kPriorityLocal)
                    binding_cap._source = (u8)Render::FrameDebugger::EBindingSource::kMaterial;
                binding_cap._key = key;
                const auto name_it = _bind_res_name_lut.find(slot);
                if (name_it != _bind_res_name_lut.end())
                    binding_cap._slot_name = capture_writer->InternString(name_it->second);
                const auto type_it = _bind_res_desc_type_lut.find(slot);
                if (type_it != _bind_res_desc_type_lut.end())
                    binding_cap._shader_resource_type = (u32)type_it->second;
                const bool is_slot_valid = (cap_cache._valid_slot_mask & (1u << slot)) != 0u;
                const bool is_slot_up_to_date = d3dcmd->IsGraphicsSlotUpToDate(slot, res);
                binding_cap._cache_result = is_slot_up_to_date ? (u8)Render::FrameDebugger::EBindingCacheResult::kSkipped
                                                                : (u8)Render::FrameDebugger::EBindingCacheResult::kBound;
                if (!is_slot_valid)
                    binding_cap._invalid_reasons = (cap_cache._root_signature_invalidated_slot_mask & (1u << slot)) != 0u
                        ? (u32)Render::FrameDebugger::EBindingInvalidReason::kRootSignatureChanged
                        : (u32)Render::FrameDebugger::EBindingInvalidReason::kSlotUninitialized;
                else if (!is_slot_up_to_date)
                {
                    const auto &old_key = cap_cache._slot_keys[slot];
                    if (old_key._resource_id != key._resource_id)
                        binding_cap._invalid_reasons |= (u32)Render::FrameDebugger::EBindingInvalidReason::kResourceChanged;
                    if (old_key._resource_type != key._resource_type)
                        binding_cap._invalid_reasons |= (u32)Render::FrameDebugger::EBindingInvalidReason::kResourceTypeChanged;
                    if (old_key._gpu_handle != key._gpu_handle)
                        binding_cap._invalid_reasons |= (u32)Render::FrameDebugger::EBindingInvalidReason::kGpuAddressChanged;
                    if (old_key._native_resource != key._native_resource)
                        binding_cap._invalid_reasons |= (u32)Render::FrameDebugger::EBindingInvalidReason::kNativeResourceChanged;
                    if (old_key._view_index != key._view_index)
                        binding_cap._invalid_reasons |= (u32)Render::FrameDebugger::EBindingInvalidReason::kViewIndexChanged;
                    if (old_key._sub_resource != key._sub_resource)
                        binding_cap._invalid_reasons |= (u32)Render::FrameDebugger::EBindingInvalidReason::kSubResourceChanged;
                    if (old_key._descriptor_heap_id != key._descriptor_heap_id)
                        binding_cap._invalid_reasons |= (u32)Render::FrameDebugger::EBindingInvalidReason::kDescriptorHeapChanged;
                }
                capture_writer->RecordBinding(binding_cap);
                cap_cache._slot_keys[slot] = key;
                cap_cache._slot_last_event_ids[slot] = capture_writer->CurrentDrawEventId();
                cap_cache._valid_slot_mask |= (1u << slot);
            }
#endif
            const bool is_descriptor_table = res._res_type == EBindResDescType::kBuffer ||
                                             res._res_type == EBindResDescType::kRWBuffer ||
                                             res._res_type == EBindResDescType::kTexture2D ||
                                             res._res_type == EBindResDescType::kTexture2DArray ||
                                             res._res_type == EBindResDescType::kCubeMap ||
                                             res._res_type == EBindResDescType::kUAVTexture2D ||
                                             res._res_type == EBindResDescType::kTexture3D ||
                                             res._res_type == EBindResDescType::kRWTexture3D;
            // Native view kind can differ between shaders sharing a root layout; the native table cache compares the actual null descriptor handle.
            if (res._p_resource == nullptr || !d3dcmd->IsGraphicsSlotUpToDate(slot, res))
            {
                BindResource(rhi_cmd, res);
                d3dcmd->UpdateGraphicsSlot(slot, res, is_descriptor_table);
                ++recording_ctx.RenderingStatesData().GfxResBindCount;
                ++recording_ctx.RenderingStatesData().ActualRootSlotBindCount;
            }
            else
            {
                ++recording_ctx.RenderingStatesData().SkippedRootSlotBindCount;
            }
        }
        // A draw may intentionally omit optional bindings that were used by the previous draw.
        // Those root slots remain valid until the root signature changes or the command list resets.
#if AILU_ENABLE_FRAME_DEBUGGER
        if (capture_writer)
        {
            const auto &cap_cache = capture_writer->StateCache();
            for (u16 slot = 0u; slot < 32u; ++slot)
            {
                const bool slot_resolved = (resolved_slot_mask & (1u << slot)) != 0u;
                if ((cap_cache._valid_slot_mask & (1u << slot)) != 0u && !slot_resolved)
                {
                    Render::FrameDebugger::PipelineBindingCapture binding_cap;
                    binding_cap._slot = slot;
                    binding_cap._source = (u8)Render::FrameDebugger::EBindingSource::kInherited;
                    binding_cap._cache_result = (u8)Render::FrameDebugger::EBindingCacheResult::kInherited;
                    binding_cap._key = cap_cache._slot_keys[slot];
                    binding_cap._inherited_from_event = cap_cache._slot_last_event_ids[slot];
                    const auto name_it = _bind_res_name_lut.find(slot);
                    if (name_it != _bind_res_name_lut.end())
                        binding_cap._slot_name = capture_writer->InternString(name_it->second);
                    const auto type_it = _bind_res_desc_type_lut.find(slot);
                    if (type_it != _bind_res_desc_type_lut.end())
                        binding_cap._shader_resource_type = (u32)type_it->second;
                    capture_writer->RecordBinding(binding_cap);
                }
                // PSO 声明了该 slot 但当前 draw 未提交、也没有继承值 → required but unbound。
                else if (!slot_resolved && _bind_res_desc_type_lut.count(slot) != 0u)
                {
                    Render::FrameDebugger::PipelineBindingCapture binding_cap;
                    binding_cap._slot = slot;
                    binding_cap._source = (u8)Render::FrameDebugger::EBindingSource::kUnknown;
                    binding_cap._cache_result = (u8)Render::FrameDebugger::EBindingCacheResult::kUnbound;
                    binding_cap._is_required = true;
                    const auto name_it = _bind_res_name_lut.find(slot);
                    if (name_it != _bind_res_name_lut.end())
                        binding_cap._slot_name = capture_writer->InternString(name_it->second);
                    const auto type_it = _bind_res_desc_type_lut.find(slot);
                    if (type_it != _bind_res_desc_type_lut.end())
                        binding_cap._shader_resource_type = (u32)type_it->second;
                    capture_writer->RecordBinding(binding_cap);
                }
            }
        }
#endif
    }

    void D3DGraphicsPipelineState::BindResource(RHICommandBuffer *cmd, const ResolvedPipelineBinding &res)
    {
        if (res._p_resource == nullptr)
        {
            if (res._res_type != EBindResDescType::kBuffer && res._res_type != EBindResDescType::kRWBuffer) return;
            if (res._slot >= _null_buffer_types.size() || _null_buffer_types[res._slot] == ENullBufferType::kUnsupported)
                throw std::invalid_argument("Explicit null graphics binding requires a reflected supported buffer view");
            D3DDescriptorMgr::Get().BindNullBufferForDraw(static_cast<D3DCommandBuffer *>(cmd), res._slot,
                _null_buffer_types[res._slot], res._res_type == EBindResDescType::kRWBuffer);
            return;
        }
        switch (res._res_type)
        {
            case EBindResDescType::kConstBuffer:
            {
                BindParams params;
                params._is_compute_pipeline = false;
                params._slot = res._slot;
                res._p_resource->Bind(cmd, params);
            }
            break;
            case EBindResDescType::kConstBufferRaw:
            {
                BindParams params;
                params._is_compute_pipeline = false;
                params._slot = res._slot;
                params._params._ub_binder._gpu_ptr = res._addi_info._gpu_handle;
                res._p_resource->Bind(cmd, params);
            }
            break;
            case EBindResDescType::kBuffer:
            {
                BindParams params;
                params._is_compute_pipeline = false;
                params._slot = res._slot;
                res._p_resource->Bind(cmd, params);
            }
            break;
            case EBindResDescType::kRWBuffer:
            {
                BindParams params;
                params._is_compute_pipeline = false;
                params._slot = res._slot;
                params._is_random_access = true;
                res._p_resource->Bind(cmd, params);
            }
            break;
            case EBindResDescType::kTexture2D:
            case EBindResDescType::kTexture2DArray:
            case EBindResDescType::kCubeMap:
            {
                BindParams params;
                params._is_compute_pipeline = false;
                params._slot = res._slot;
                params._params._texture_binder._sub_res = res._addi_info._sub_res;
                params._params._texture_binder._view_idx = res._addi_info._view_index;
                res._p_resource->Bind(cmd, params);
            }
            break;
            case EBindResDescType::kUAVTexture2D:
            case EBindResDescType::kRWTexture3D:
            {
                auto *texture = dynamic_cast<Texture *>(res._p_resource);
                if (!texture || !texture->IsReady()) throw std::invalid_argument("Graphics storage binding requires a ready texture");
                if (res._addi_info._view_index != Texture::kMainSRVIndex || res._addi_info._sub_res != UINT32_MAX)
                    throw std::invalid_argument("Explicit graphics storage selectors require the typed texture view API");
                auto *command = static_cast<D3DCommandBuffer *>(cmd);
                if (command->IsActiveRenderTarget(texture)) throw std::invalid_argument("Graphics storage texture is already an active render target");
                const auto physical = texture->GetPhysicalTextureDesc();
                if ((res._res_type == EBindResDescType::kRWTexture3D) != (physical._dimension == RHI::ETextureDimension::k3D))
                    throw std::invalid_argument("Graphics storage texture dimension does not match shader reflection");
                // The old default selector denotes a resource binding. Its declared UAV type selects mip zero storage, not the main SRV.
                const auto view = texture->GetOrCreateTextureView(RHI::DefaultTextureViewDesc(physical, RHI::EViewType::kStorage));
                if (!texture->BindTextureView(cmd, view, res._slot, false))
                    throw std::invalid_argument("Graphics storage texture view became invalid during recording");
            }
            break;
            case EBindResDescType::kTexture3D:
            {
                BindParams params;
                params._is_compute_pipeline = false;
                params._slot = res._slot;
                params._params._texture_binder._sub_res = res._addi_info._sub_res;
                params._params._texture_binder._view_idx = res._addi_info._view_index;
                res._p_resource->Bind(cmd, params);
            }
            break;
            case EBindResDescType::kSampler:
                break;
            case EBindResDescType::kCBufferAttribute:
                break;
            default:
                break;
        }
    }
}// namespace Ailu::RHI::DX12
