#include "RHI/DX12/D3DTextureFactory.h"
#include "RHI/DX12/D3DBufferFactory.h"
#include "RHI/DX12/D3DPipelineDesc.h"
#include "Render/PsoKey.h"
#include <Windows.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <source_location>
#include <stdexcept>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace Ailu::RHI;
using namespace Ailu::RHI::DX12;

namespace
{
    void CheckHr(HRESULT result, const char *context = nullptr, const std::source_location location = std::source_location::current())
    {
        if (FAILED(result))
            throw std::runtime_error(std::string(context ? context : location.function_name()) + " at " + location.file_name() + ':' +
                std::to_string(location.line()) + " failed: " + std::to_string(static_cast<unsigned long>(result)));
    }

    struct Results
    {
        unsigned _checks = 0, _failures = 0, _gpu_cases = 0;
        std::filesystem::path _output;
        std::ofstream _tests;
        void Expect(bool condition, const std::string &name)
        {
            ++_checks;
            if (!condition) ++_failures;
            _tests << (condition ? "PASS " : "FAIL ") << name << '\n' << std::flush;
            if (!condition) std::cerr << "FAIL " << name << '\n';
        }
    };

    struct DebugLog
    {
        std::atomic<unsigned> _errors = 0;
        std::mutex _mutex;
        std::ofstream _stream;
        static void CALLBACK Message(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id,
                                     LPCSTR description, void *context)
        {
            auto &log = *static_cast<DebugLog *>(context);
            if (severity == D3D12_MESSAGE_SEVERITY_ERROR || severity == D3D12_MESSAGE_SEVERITY_CORRUPTION) ++log._errors;
            std::lock_guard lock(log._mutex);
            log._stream << static_cast<unsigned>(severity) << ' ' << static_cast<unsigned>(id) << ' ' << description << '\n';
        }
    };

    struct GpuFixture
    {
        ID3D12Device *_device;
        ComPtr<ID3D12CommandQueue> _queue;
        ComPtr<ID3D12CommandAllocator> _allocator;
        ComPtr<ID3D12GraphicsCommandList> _list;
        ComPtr<ID3D12Fence> _fence;
        UINT64 _fence_value = 0;
        explicit GpuFixture(ID3D12Device *device) : _device(device)
        {
            D3D12_COMMAND_QUEUE_DESC queue{};
            queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            CheckHr(device->CreateCommandQueue(&queue, IID_PPV_ARGS(&_queue)));
            CheckHr(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&_allocator)));
            CheckHr(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, _allocator.Get(), nullptr, IID_PPV_ARGS(&_list)));
            CheckHr(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_fence)));
        }
        void Complete()
        {
            CheckHr(_list->Close());
            ID3D12CommandList *lists[] = {_list.Get()};
            _queue->ExecuteCommandLists(1, lists);
            CheckHr(_queue->Signal(_fence.Get(), ++_fence_value));
            HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (event == nullptr) throw std::runtime_error("Fence event creation failed");
            const auto result = _fence->SetEventOnCompletion(_fence_value, event);
            const auto waited = SUCCEEDED(result) ? WaitForSingleObject(event, 60000) : WAIT_FAILED;
            CloseHandle(event);
            if (FAILED(result) || waited != WAIT_OBJECT_0) throw std::runtime_error("GPU fence wait failed");
            CheckHr(_device->GetDeviceRemovedReason());
            CheckHr(_allocator->Reset());
            CheckHr(_list->Reset(_allocator.Get(), nullptr));
        }
        void Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            if (before == after) return;
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
            _list->ResourceBarrier(1, &barrier);
        }
        ComPtr<ID3D12Resource> Buffer(UINT64 size, EMemoryUsage memory, EBufferUsage usage)
        {
            ComPtr<ID3D12Resource> resource;
            const auto created = CreateCommittedBuffer(_device, {size, usage, memory}, resource.GetAddressOf());
            if (!created) throw std::runtime_error(created._error ? created._error : "buffer creation failed");
            return resource;
        }
        ComPtr<ID3D12Resource> Texture(const TextureDesc &desc, D3D12_RESOURCE_STATES state)
        {
            ComPtr<ID3D12Resource> resource;
            const auto created = CreateCommittedTexture(_device, desc, state, nullptr, resource.GetAddressOf());
            if (!created) throw std::runtime_error(created._error ? created._error : "texture creation failed");
            return resource;
        }
    };

    GraphicsPipelineDesc BasicDesc()
    {
        GraphicsPipelineDesc desc;
        desc._shaders = {{EShaderStage::kVertex, 1, 2}, {EShaderStage::kPixel, 3, 4}};
        desc._depth_stencil._depth_test_enabled = false;
        desc._depth_stencil._depth_write_enabled = false;
        desc._rasterizer._cull_mode = ECullMode::kNone;
        desc._render_targets._color_count = 1;
        desc._render_targets._colors[0] = EPixelFormat::kRGBA32Float;
        return desc;
    }

    void TestPipelineMappings(GpuFixture &, Results &results)
    {
        auto desc = BasicDesc();
        D3D12_GRAPHICS_PIPELINE_STATE_DESC native{};
        std::vector<D3D12_INPUT_ELEMENT_DESC> inputs;
        std::ofstream snapshots(results._output / "native-state.csv");
        snapshots << "case,field,actual\n";
        for (unsigned cull = 0; cull < 3; ++cull)
            for (unsigned fill = 0; fill < 2; ++fill)
                for (unsigned front = 0; front < 2; ++front)
                {
                    desc._rasterizer._cull_mode = static_cast<ECullMode>(cull);
                    desc._rasterizer._fill_mode = static_cast<EFillMode>(fill);
                    desc._rasterizer._front_face = static_cast<EFrontFace>(front);
                    desc._rasterizer._depth_bias = -7;
                    desc._rasterizer._depth_bias_clamp = 2;
                    desc._rasterizer._slope_scaled_depth_bias = .5f;
                    ConvertGraphicsPipelineDesc(desc, native, inputs);
                    const auto id = cull * 4 + fill * 2 + front;
                    snapshots << "raster-" << id << ",cull," << native.RasterizerState.CullMode << '\n'
                        << "raster-" << id << ",fill," << native.RasterizerState.FillMode << '\n'
                        << "raster-" << id << ",front_ccw," << native.RasterizerState.FrontCounterClockwise << '\n';
                    results.Expect(native.RasterizerState.CullMode == cull + 1 && native.RasterizerState.FillMode == fill + 2 &&
                        native.RasterizerState.FrontCounterClockwise == front && native.RasterizerState.DepthBias == -7 &&
                        native.RasterizerState.DepthBiasClamp == 2 && native.RasterizerState.SlopeScaledDepthBias == .5f,
                        "PSO-01 exact cull/fill/front-face/bias mapping " + std::to_string(cull * 4 + fill * 2 + front));
                }
        desc = BasicDesc();
        desc._render_targets._depth_stencil = EPixelFormat::kD24UnormS8Uint;
        desc._depth_stencil = {true, true, ECompareFunc::kGreaterEqual, true, 0x3f, 0x7f,
            {ECompareFunc::kLess, EStencilOp::kReplace, EStencilOp::kIncrementClamp, EStencilOp::kInvert},
            {ECompareFunc::kNotEqual, EStencilOp::kZero, EStencilOp::kDecrementClamp, EStencilOp::kIncrementWrap}};
        ConvertGraphicsPipelineDesc(desc, native, inputs);
        results.Expect(native.DepthStencilState.DepthEnable && native.DepthStencilState.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL &&
            native.DepthStencilState.DepthFunc == D3D12_COMPARISON_FUNC_GREATER_EQUAL, "PSO-02 reverse-Z enabled/write/compare mapping");
        const auto &depth = native.DepthStencilState;
        snapshots << "stencil,depth_compare," << depth.DepthFunc << '\n'
            << "stencil,front_compare," << depth.FrontFace.StencilFunc << '\n'
            << "stencil,front_fail," << depth.FrontFace.StencilFailOp << '\n'
            << "stencil,front_depth_fail," << depth.FrontFace.StencilDepthFailOp << '\n'
            << "stencil,front_pass," << depth.FrontFace.StencilPassOp << '\n'
            << "stencil,back_compare," << depth.BackFace.StencilFunc << '\n'
            << "stencil,back_fail," << depth.BackFace.StencilFailOp << '\n'
            << "stencil,back_depth_fail," << depth.BackFace.StencilDepthFailOp << '\n'
            << "stencil,back_pass," << depth.BackFace.StencilPassOp << '\n'
            << "stencil,read_mask," << static_cast<unsigned>(depth.StencilReadMask) << '\n'
            << "stencil,write_mask," << static_cast<unsigned>(depth.StencilWriteMask) << '\n';
        results.Expect(depth.StencilEnable && depth.StencilReadMask == 0x3f && depth.StencilWriteMask == 0x7f &&
            depth.FrontFace.StencilFunc == D3D12_COMPARISON_FUNC_LESS && depth.FrontFace.StencilFailOp == D3D12_STENCIL_OP_REPLACE &&
            depth.FrontFace.StencilDepthFailOp == D3D12_STENCIL_OP_INCR_SAT && depth.FrontFace.StencilPassOp == D3D12_STENCIL_OP_INVERT &&
            depth.BackFace.StencilFunc == D3D12_COMPARISON_FUNC_NOT_EQUAL && depth.BackFace.StencilFailOp == D3D12_STENCIL_OP_ZERO &&
            depth.BackFace.StencilDepthFailOp == D3D12_STENCIL_OP_DECR_SAT && depth.BackFace.StencilPassOp == D3D12_STENCIL_OP_INCR,
            "PSO-03 independent front/back compare/fail/depth-fail/pass/masks mapping");
        desc = BasicDesc();
        desc._render_targets._color_count = 2;
        desc._render_targets._colors[1] = EPixelFormat::kRGBA8Unorm;
        desc._blend[0] = {true, EBlendFactor::kSrcAlpha, EBlendFactor::kOneMinusSrcAlpha, EBlendOp::kAdd,
            EBlendFactor::kOne, EBlendFactor::kZero, EBlendOp::kMax, EColorWriteMask::kRGBA};
        desc._blend[1] = {true, EBlendFactor::kOne, EBlendFactor::kOne, EBlendOp::kReverseSubtract,
            EBlendFactor::kDstAlpha, EBlendFactor::kSrcAlpha, EBlendOp::kMin, EColorWriteMask::kRed | EColorWriteMask::kBlue};
        ConvertGraphicsPipelineDesc(desc, native, inputs);
        snapshots << "mrt,independent," << native.BlendState.IndependentBlendEnable << '\n'
            << "mrt,rt0_src," << native.BlendState.RenderTarget[0].SrcBlend << '\n'
            << "mrt,rt0_dst," << native.BlendState.RenderTarget[0].DestBlend << '\n'
            << "mrt,rt0_alpha_op," << native.BlendState.RenderTarget[0].BlendOpAlpha << '\n'
            << "mrt,rt1_color_op," << native.BlendState.RenderTarget[1].BlendOp << '\n'
            << "mrt,rt1_alpha_op," << native.BlendState.RenderTarget[1].BlendOpAlpha << '\n'
            << "mrt,rt1_write_mask," << static_cast<unsigned>(native.BlendState.RenderTarget[1].RenderTargetWriteMask) << '\n';
        results.Expect(native.BlendState.IndependentBlendEnable && native.BlendState.RenderTarget[0].SrcBlend == D3D12_BLEND_SRC_ALPHA &&
            native.BlendState.RenderTarget[0].DestBlend == D3D12_BLEND_INV_SRC_ALPHA && native.BlendState.RenderTarget[0].BlendOpAlpha == D3D12_BLEND_OP_MAX &&
            native.BlendState.RenderTarget[1].BlendOp == D3D12_BLEND_OP_REV_SUBTRACT &&
            native.BlendState.RenderTarget[1].BlendOpAlpha == D3D12_BLEND_OP_MIN && native.BlendState.RenderTarget[1].RenderTargetWriteMask == 5,
            "PSO-04 independent MRT color/alpha equations and write masks");
        desc = BasicDesc();
        desc._vertex_input._bindings = {{5, 32}, {9, 24, EVertexInputRate::kInstance, 2}};
        desc._vertex_input._attributes = {{0, 5, 8, EPixelFormat::kRGB32Float, "POSITION", 0},
            {1, 9, 4, EPixelFormat::kRGBA32Float, "COLOR", 1}};
        ConvertGraphicsPipelineDesc(desc, native, inputs);
        snapshots << "vertex,slot0," << inputs[0].InputSlot << '\n'
            << "vertex,offset0," << inputs[0].AlignedByteOffset << '\n'
            << "vertex,slot1," << inputs[1].InputSlot << '\n'
            << "vertex,offset1," << inputs[1].AlignedByteOffset << '\n'
            << "vertex,instance_class," << inputs[1].InputSlotClass << '\n'
            << "vertex,instance_step," << inputs[1].InstanceDataStepRate << '\n';
        results.Expect(inputs.size() == 2 && inputs[0].InputSlot == 5 && inputs[0].AlignedByteOffset == 8 &&
            inputs[0].InputSlotClass == D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA && inputs[1].InputSlot == 9 &&
            inputs[1].AlignedByteOffset == 4 && inputs[1].InputSlotClass == D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA &&
            inputs[1].InstanceDataStepRate == 2 && inputs[1].SemanticIndex == 1 && std::string(inputs[1].SemanticName) == "COLOR",
            "PSO-05 multi-stream offsets/semantic/instance step-rate exact mapping");
        Ailu::Render::GraphicsPsoKeyDesc recipe;
        recipe._render_target_count = 1;
        recipe._render_target_formats[0] = DXGI_FORMAT_R32G32B32A32_FLOAT;
        recipe._depth_stencil._depth_enable = false;
        recipe._depth_stencil._depth_write_mask = 0;
        recipe._input_layout = {{"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 5, 4, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"COLOR", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 9, 4, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 2}};
        auto replay = BasicDesc();
        replay._vertex_input._bindings = {{5, 32}};
        AdaptCanonicalGraphicsPsoState(recipe, replay);
        ConvertGraphicsPipelineDesc(replay, native, inputs);
        results.Expect(inputs.size() == 2 && inputs[0].InputSlot == 5 && inputs[0].AlignedByteOffset == 4 &&
            inputs[0].Format == DXGI_FORMAT_R32G32_FLOAT && inputs[1].InputSlot == 9 && inputs[1].AlignedByteOffset == 4 &&
            inputs[1].Format == DXGI_FORMAT_R32G32B32A32_FLOAT && inputs[1].InstanceDataStepRate == 2 &&
            replay._vertex_input._bindings[0]._stride == 32 && replay._vertex_input._bindings[1]._stride == 20,
            "PSO-09 recipe reconstructs exact native input semantics/format/slots/offsets/rate; dynamic stride preserves sufficient current extent");
        auto malformed_recipe = recipe;
        malformed_recipe._input_layout.push_back({"COLOR", 2, DXGI_FORMAT_R32_FLOAT, 9, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        bool conflict_rejected = false;
        try { AdaptCanonicalGraphicsPsoState(malformed_recipe, replay); } catch (const std::invalid_argument &) { conflict_rejected = true; }
        results.Expect(conflict_rejected, "PSO-09 recipe rejects conflicting instance classifications in a vertex slot");
        desc = BasicDesc();
        const std::array<D3D_PRIMITIVE_TOPOLOGY, 5> topology_values{D3D_PRIMITIVE_TOPOLOGY_POINTLIST, D3D_PRIMITIVE_TOPOLOGY_LINELIST,
            D3D_PRIMITIVE_TOPOLOGY_LINESTRIP, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP};
        for (unsigned index = 0; index < topology_values.size(); ++index)
        {
            desc._topology = static_cast<EPrimitiveTopology>(index);
            ConvertGraphicsPipelineDesc(desc, native, inputs);
            results.Expect(ToD3DPrimitiveTopology(desc._topology) == topology_values[index] &&
                native.PrimitiveTopologyType == (index == 0 ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT :
                    (index < 3 ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE)),
                "PSO-06 topology native family and exact IA list/strip " + std::to_string(index));
        }
        desc._topology = EPrimitiveTopology::kPatchList;
        desc._patch_control_points = 3;
        desc._shaders.push_back({EShaderStage::kHull, 5, 6});
        desc._shaders.push_back({EShaderStage::kDomain, 7, 8});
        bool rejected = false;
        try { ConvertGraphicsPipelineDesc(desc, native, inputs); } catch (const std::invalid_argument &) { rejected = true; }
        results.Expect(rejected && ToD3DPrimitiveTopology(EPrimitiveTopology::kPatchList, 3) == D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST,
            "PSO-06 patch IA maps exactly; current snapshot adapter explicitly rejects unsupported tessellation");
        desc = BasicDesc();
        desc._multisample = {4, 0, 0x55aa55aa, true};
        ConvertGraphicsPipelineDesc(desc, native, inputs);
        snapshots << "msaa,count," << native.SampleDesc.Count << '\n'
            << "msaa,quality," << native.SampleDesc.Quality << '\n'
            << "msaa,mask," << native.SampleMask << '\n'
            << "msaa,a2c," << native.BlendState.AlphaToCoverageEnable << '\n'
            << "msaa,rtv," << native.RTVFormats[0] << '\n';
        results.Expect(native.SampleDesc.Count == 4 && native.SampleDesc.Quality == 0 && native.SampleMask == 0x55aa55aa &&
            native.BlendState.AlphaToCoverageEnable && native.RTVFormats[0] == DXGI_FORMAT_R32G32B32A32_FLOAT,
            "PSO-07 sample count/quality/mask/alpha-to-coverage/typed RTV mapping");
        desc._multisample._sample_count = 3;
        rejected = false;
        try { ConvertGraphicsPipelineDesc(desc, native, inputs); } catch (const std::invalid_argument &) { rejected = true; }
        results.Expect(rejected, "PSO-07 illegal sample count rejects before native creation");
        desc = BasicDesc();
        desc._blend[0]._enabled = true;
        desc._blend[0]._src_color = EBlendFactor::kConstantAlpha;
        rejected = false;
        try { ConvertGraphicsPipelineDesc(desc, native, inputs); } catch (const std::invalid_argument &) { rejected = true; }
        results.Expect(rejected, "PSO-04 unsupported independent constant-alpha color equation rejects, never silently maps to zero");
        desc._blend[0]._src_color = EBlendFactor::kConstantColor;
        desc._blend[0]._src_alpha = EBlendFactor::kConstantAlpha;
        ConvertGraphicsPipelineDesc(desc, native, inputs);
        results.Expect(native.BlendState.RenderTarget[0].SrcBlend == D3D12_BLEND_BLEND_FACTOR &&
            native.BlendState.RenderTarget[0].SrcBlendAlpha == D3D12_BLEND_BLEND_FACTOR,
            "PSO-04 exact constant color and constant alpha-in-alpha native mapping");
    }

    struct RasterShader
    {
        ComPtr<ID3D12RootSignature> _root;
        ComPtr<ID3DBlob> _vertex, _pixel;
        explicit RasterShader(ID3D12Device *device, bool instanced = false)
        {
            const D3D12_ROOT_PARAMETER parameter{D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS, {}, D3D12_SHADER_VISIBILITY_ALL};
            auto constants = parameter;
            constants.Constants = {0, 0, 9};
            const D3D12_ROOT_SIGNATURE_DESC root_desc{1, &constants, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
            ComPtr<ID3DBlob> serialized, errors;
            CheckHr(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors));
            CheckHr(device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&_root)));
            const char *source = instanced ?
                "struct V{float4 p:SV_Position;float4 c:COLOR0;};V VS(float2 p:POSITION,float4 c:COLOR1){V v;v.p=float4(p,.5,1);v.c=c;return v;}"
                "struct O{float4 a:SV_Target0;float4 b:SV_Target1;};O PS(V v){O o;o.a=v.c;o.b=v.c;return o;}" :
                "cbuffer C:register(b0){float4 a;float4 b;float z;}"
                "float4 VS(uint id:SV_VertexID):SV_Position{float2 p[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};return float4(p[id],z,1);}"
                "struct O{float4 a:SV_Target0;float4 b:SV_Target1;};O PS(){O o;o.a=a;o.b=b;return o;}";
            CheckHr(D3DCompile(source, std::strlen(source), "M11 independent native fixture", nullptr, nullptr,
                "VS", "vs_5_1", D3DCOMPILE_ENABLE_STRICTNESS, 0, &_vertex, &errors));
            CheckHr(D3DCompile(source, std::strlen(source), "M11 independent native fixture", nullptr, nullptr,
                "PS", "ps_5_1", D3DCOMPILE_ENABLE_STRICTNESS, 0, &_pixel, &errors));
        }
        ComPtr<ID3D12PipelineState> Pipeline(ID3D12Device *device, const GraphicsPipelineDesc &desc, bool legacy_depth_control = false)
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC native{};
            std::vector<D3D12_INPUT_ELEMENT_DESC> inputs;
            ConvertGraphicsPipelineDesc(desc, native, inputs);
            native.pRootSignature = _root.Get();
            native.VS = {_vertex->GetBufferPointer(), _vertex->GetBufferSize()};
            native.PS = {_pixel->GetBufferPointer(), _pixel->GetBufferSize()};
            // Independent control of the pre-M11 native payload: shader defaults enabled depth even when no DSV was declared.
            if (legacy_depth_control)
            {
                native.DepthStencilState.DepthEnable = TRUE;
                native.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
                native.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
                native.DSVFormat = DXGI_FORMAT_UNKNOWN;
            }
            ComPtr<ID3D12PipelineState> pipeline;
            CheckHr(device->CreateGraphicsPipelineState(&native, IID_PPV_ARGS(&pipeline)));
            return pipeline;
        }
    };

    void TestPipelineRaster(GpuFixture &gpu, Results &results)
    {
        RasterShader shader(gpu._device);
        for (const auto topology : {EPrimitiveTopology::kPointList, EPrimitiveTopology::kLineList, EPrimitiveTopology::kLineStrip,
                                   EPrimitiveTopology::kTriangleList, EPrimitiveTopology::kTriangleStrip})
        {
            auto topology_desc = BasicDesc();
            topology_desc._topology = topology;
            results.Expect(shader.Pipeline(gpu._device, topology_desc) != nullptr,
                "PSO-06 actual native PSO creates for supported topology " + std::to_string(static_cast<unsigned>(topology)));
        }
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2};
        ComPtr<ID3D12DescriptorHeap> rtv_heap, dsv_heap;
        CheckHr(gpu._device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&rtv_heap)));
        heap_desc = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1};
        CheckHr(gpu._device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&dsv_heap)));
        const auto dsv = dsv_heap->GetCPUDescriptorHandleForHeapStart();
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 2> rtvs{rtv_heap->GetCPUDescriptorHandleForHeapStart(), rtv_heap->GetCPUDescriptorHandleForHeapStart()};
        rtvs[1].ptr += gpu._device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        TextureDesc color_desc;
        color_desc._extent = {4, 4, 1};
        color_desc._format = EPixelFormat::kRGBA32Float;
        color_desc._usage = ETextureUsage::kColorAttachment | ETextureUsage::kCopySource;
        auto color0 = gpu.Texture(color_desc, D3D12_RESOURCE_STATE_RENDER_TARGET);
        auto color1 = gpu.Texture(color_desc, D3D12_RESOURCE_STATE_RENDER_TARGET);
        gpu._device->CreateRenderTargetView(color0.Get(), nullptr, rtvs[0]);
        gpu._device->CreateRenderTargetView(color1.Get(), nullptr, rtvs[1]);
        auto depth_desc = color_desc;
        depth_desc._format = EPixelFormat::kD24UnormS8Uint;
        depth_desc._usage = ETextureUsage::kDepthStencilAttachment;
        auto depth = gpu.Texture(depth_desc, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        D3D12_DEPTH_STENCIL_VIEW_DESC dsv_desc{DXGI_FORMAT_D24_UNORM_S8_UINT, D3D12_DSV_DIMENSION_TEXTURE2D};
        gpu._device->CreateDepthStencilView(depth.Get(), &dsv_desc, dsv);
        const auto setup = [&](bool depth_enabled, unsigned targets = 1)
        {
            const D3D12_VIEWPORT viewport{0, 0, 4, 4, 0, 1};
            const D3D12_RECT scissor{0, 0, 4, 4};
            gpu._list->SetGraphicsRootSignature(shader._root.Get());
            gpu._list->RSSetViewports(1, &viewport);
            gpu._list->RSSetScissorRects(1, &scissor);
            gpu._list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            gpu._list->OMSetRenderTargets(targets, rtvs.data(), FALSE, depth_enabled ? &dsv : nullptr);
        };
        const auto draw = [&](ID3D12PipelineState *pipeline, std::array<float, 4> a, std::array<float, 4> b, float z)
        {
            const std::array<float, 9> constants{a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3], z};
            gpu._list->SetPipelineState(pipeline);
            gpu._list->SetGraphicsRoot32BitConstants(0, 9, constants.data(), 0);
            gpu._list->DrawInstanced(3, 1, 0, 0);
        };
        const auto pixels = [&](ID3D12Resource *resource, std::array<float, 4> expected, const std::string &name)
        {
            const auto native_desc = resource->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT64 bytes = 0;
            gpu._device->GetCopyableFootprints(&native_desc, 0, 1, 0, &footprint, nullptr, nullptr, &bytes);
            auto readback = gpu.Buffer(bytes, EMemoryUsage::kCpuReadback, EBufferUsage::kCopyDestination);
            gpu.Transition(resource, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
            source.pResource = resource;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            gpu._list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            gpu.Transition(resource, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
            gpu.Complete();
            const D3D12_RANGE range{0, static_cast<SIZE_T>(bytes)}, no_write{};
            unsigned char *mapped = nullptr;
            CheckHr(readback->Map(0, &range, reinterpret_cast<void **>(&mapped)));
            std::ofstream samples(results._output / ("gpu-case-" + std::to_string(results._gpu_cases) + ".csv"));
            samples << "x,y,channel,actual\n";
            bool equal = true;
            for (unsigned y = 0; y < 4; ++y)
                for (unsigned x = 0; x < 4; ++x)
                {
                    std::array<float, 4> actual;
                    std::memcpy(actual.data(), mapped + footprint.Offset + y * footprint.Footprint.RowPitch + x * 16, 16);
                    for (unsigned channel = 0; channel < 4; ++channel)
                        samples << x << ',' << y << ',' << channel << ',' << actual[channel] << '\n';
                    equal &= actual == expected;
                    if (actual != expected)
                        std::cerr << name << " pixel=" << x << ',' << y << " got=" << actual[0] << ',' << actual[1]
                            << ',' << actual[2] << ',' << actual[3] << '\n';
                }
            readback->Unmap(0, &no_write);
            results.Expect(equal, name);
            ++results._gpu_cases;
        };
        const std::array<float, 4> clear{0, 0, 0, 0}, red{1, 0, 0, 1}, green{0, 1, 0, 1}, blue{0, 0, 1, 1};
        auto desc = BasicDesc();
        desc._render_targets._depth_stencil = EPixelFormat::kD24UnormS8Uint;
        desc._depth_stencil._depth_test_enabled = true;
        desc._depth_stencil._depth_write_enabled = true;
        auto reverse_z = shader.Pipeline(gpu._device, desc);
        auto never_desc = desc;
        never_desc._depth_stencil._depth_compare = ECompareFunc::kNever;
        never_desc._depth_stencil._depth_write_enabled = false;
        auto never = shader.Pipeline(gpu._device, never_desc);
        gpu._list->ClearRenderTargetView(rtvs[0], clear.data(), 0, nullptr);
        gpu._list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0, 0, 0, nullptr);
        setup(true);
        draw(reverse_z.Get(), red, red, .75f);
        draw(reverse_z.Get(), green, green, .25f);
        draw(never.Get(), blue, blue, 1);
        pixels(color0.Get(), red, "PSO-02 independent GPU reverse-Z nearer wins; Never/write-off rejects all fragments");

        desc = BasicDesc();
        desc._render_targets._depth_stencil = EPixelFormat::kD24UnormS8Uint;
        desc._depth_stencil._stencil_enabled = true;
        desc._depth_stencil._front._pass_op = EStencilOp::kReplace;
        desc._depth_stencil._back._pass_op = EStencilOp::kReplace;
        desc._blend[0]._write_mask = EColorWriteMask::kNone;
        auto stencil_write = shader.Pipeline(gpu._device, desc);
        auto stencil_test_desc = desc;
        stencil_test_desc._depth_stencil._front = {ECompareFunc::kEqual};
        stencil_test_desc._depth_stencil._back = {ECompareFunc::kEqual};
        stencil_test_desc._blend[0]._write_mask = EColorWriteMask::kRGBA;
        auto stencil_test = shader.Pipeline(gpu._device, stencil_test_desc);
        gpu._list->ClearRenderTargetView(rtvs[0], clear.data(), 0, nullptr);
        gpu._list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 0, 0, 0, nullptr);
        setup(true);
        gpu._list->OMSetStencilRef(3);
        draw(stencil_write.Get(), red, red, .5f);
        draw(stencil_test.Get(), green, green, .5f);
        gpu._list->OMSetStencilRef(7);
        draw(stencil_test.Get(), blue, blue, .5f);
        pixels(color0.Get(), green, "PSO-03 GPU stencil replace/read-compare with dynamic reference preserves correct fragment");

        desc = BasicDesc();
        desc._render_targets._color_count = 2;
        desc._render_targets._colors[1] = EPixelFormat::kRGBA32Float;
        desc._blend[0]._enabled = true;
        desc._blend[1]._enabled = true;
        desc._blend[1]._src_color = EBlendFactor::kOne;
        desc._blend[1]._dst_color = EBlendFactor::kOne;
        desc._blend[1]._write_mask = EColorWriteMask::kRed | EColorWriteMask::kGreen;
        auto mrt = shader.Pipeline(gpu._device, desc);
        gpu._list->ClearRenderTargetView(rtvs[0], blue.data(), 0, nullptr);
        gpu._list->ClearRenderTargetView(rtvs[1], blue.data(), 0, nullptr);
        setup(false, 2);
        draw(mrt.Get(), {1, 0, 0, .5f}, {.25f, .5f, .75f, .5f}, .5f);
        pixels(color0.Get(), {.5f, 0, .5f, .5f}, "PSO-04 GPU MRT0 color alpha blending with separate alpha equation");
        pixels(color1.Get(), {.25f, .5f, 1, 1}, "PSO-04 GPU MRT1 independent additive RG-only write mask");

        RasterShader instance_shader(gpu._device, true);
        desc = BasicDesc();
        desc._vertex_input._bindings = {{5, 12}, {9, 20, EVertexInputRate::kInstance, 2}};
        desc._vertex_input._attributes = {{0, 5, 4, EPixelFormat::kRG32Float, "POSITION", 0},
            {1, 9, 4, EPixelFormat::kRGBA32Float, "COLOR", 1}};
        desc._blend[0] = {true, EBlendFactor::kOne, EBlendFactor::kOne, EBlendOp::kAdd,
            EBlendFactor::kOne, EBlendFactor::kOne, EBlendOp::kAdd, EColorWriteMask::kRGBA};
        auto instanced = instance_shader.Pipeline(gpu._device, desc);
        const std::array<float, 9> vertices{99, -1, -1, 99, -1, 3, 99, 3, -1};
        const std::array<float, 10> instances{99, .125f, .25f, 0, .125f, 99, .5f, 0, .5f, .5f};
        auto vertex_buffer = gpu.Buffer(sizeof(vertices), EMemoryUsage::kCpuUpload, EBufferUsage::kVertex);
        auto instance_buffer = gpu.Buffer(sizeof(instances), EMemoryUsage::kCpuUpload, EBufferUsage::kVertex);
        const auto write = [](ID3D12Resource *resource, const void *data, std::size_t size)
        {
            void *mapped = nullptr;
            const D3D12_RANGE no_read{};
            CheckHr(resource->Map(0, &no_read, &mapped));
            std::memcpy(mapped, data, size);
            const D3D12_RANGE written{0, size};
            resource->Unmap(0, &written);
        };
        write(vertex_buffer.Get(), vertices.data(), sizeof(vertices));
        write(instance_buffer.Get(), instances.data(), sizeof(instances));
        gpu._list->ClearRenderTargetView(rtvs[0], clear.data(), 0, nullptr);
        setup(false);
        gpu._list->SetGraphicsRootSignature(instance_shader._root.Get());
        gpu._list->SetPipelineState(instanced.Get());
        const D3D12_VERTEX_BUFFER_VIEW vb{vertex_buffer->GetGPUVirtualAddress(), sizeof(vertices), 12};
        const D3D12_VERTEX_BUFFER_VIEW ib{instance_buffer->GetGPUVirtualAddress(), sizeof(instances), 20};
        gpu._list->IASetVertexBuffers(5, 1, &vb);
        gpu._list->IASetVertexBuffers(9, 1, &ib);
        gpu._list->DrawInstanced(3, 3, 0, 0);
        pixels(color0.Get(), {.75f, .5f, .5f, .75f}, "PSO-05 GPU sparse multi-stream slots/offsets and instance step-rate two");

        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS supported{DXGI_FORMAT_R32G32B32A32_FLOAT, 4};
        CheckHr(gpu._device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &supported, sizeof(supported)));
        results.Expect(supported.NumQualityLevels > 0, "PSO-07 actual device supports requested four-sample float render target");
        if (supported.NumQualityLevels == 0) throw std::runtime_error("Four-sample float render target unavailable");
        auto msaa_desc = color_desc;
        msaa_desc._sample_count = 4;
        auto msaa = gpu.Texture(msaa_desc, D3D12_RESOURCE_STATE_RENDER_TARGET);
        gpu._device->CreateRenderTargetView(msaa.Get(), nullptr, rtvs[0]);
        desc = BasicDesc();
        desc._multisample = {4, 0, UINT32_MAX, true};
        auto msaa_pipeline = shader.Pipeline(gpu._device, desc);
        gpu._list->ClearRenderTargetView(rtvs[0], clear.data(), 0, nullptr);
        setup(false);
        draw(msaa_pipeline.Get(), {.25f, .5f, .75f, 1}, red, .5f);
        gpu.Transition(msaa.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
        gpu.Transition(color0.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_DEST);
        gpu._list->ResolveSubresource(color0.Get(), 0, msaa.Get(), 0, DXGI_FORMAT_R32G32B32A32_FLOAT);
        gpu.Transition(color0.Get(), D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET);
        pixels(color0.Get(), {.25f, .5f, .75f, 1}, "PSO-07 GPU four-sample alpha-to-coverage full-alpha and native resolve exact pixels");

        gpu._device->CreateRenderTargetView(color0.Get(), nullptr, rtvs[0]);
        auto legacy_depth_control = shader.Pipeline(gpu._device, BasicDesc(), true);
        gpu._list->ClearRenderTargetView(rtvs[0], clear.data(), 0, nullptr);
        setup(false);
        draw(legacy_depth_control.Get(), green, green, .75f);
        draw(legacy_depth_control.Get(), red, red, .125f);
        pixels(color0.Get(), red,
            "PSO-02 independent old-native control: DepthEnableTRUE/WriteALL/GreaterEqual with DSVFormatUnknown and no DSV makes both fragments pass");
    }
}

int main(int argc, char **argv)
{
    std::filesystem::path output;
    bool gbv = false;
    for (int index = 1; index < argc; ++index)
    {
        const std::string argument = argv[index];
        if (argument == "--output" && index + 1 < argc) output = argv[++index];
        else if (argument == "--gbv") gbv = true;
        else return 2;
    }
    output = std::filesystem::absolute(output);
    if (!output.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || std::filesystem::exists(output)) return 2;
    std::filesystem::create_directories(output);
    Results results;
    results._output = output;
    results._tests.open(output / "tests.log");
    DebugLog log;
    log._stream.open(output / "debug-messages.log");
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12InfoQueue1> info;
    ComPtr<ID3D12InfoQueue> stored_info;
    DWORD cookie = 0;
    bool registered = false, runtime_failed = false;
    const char *message_transport = "unavailable";
    try
    {
        ComPtr<ID3D12Debug1> debug;
        CheckHr(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)), "D3D12GetDebugInterface(ID3D12Debug1)");
        debug->EnableDebugLayer();
        debug->SetEnableGPUBasedValidation(gbv ? TRUE : FALSE);
        ComPtr<IDXGIFactory6> factory;
        CheckHr(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
        for (UINT index = 0;; ++index)
        {
            ComPtr<IDXGIAdapter1> adapter;
            const auto enumerated = factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
            if (enumerated == DXGI_ERROR_NOT_FOUND) throw std::runtime_error("No hardware DX12 adapter");
            CheckHr(enumerated);
            DXGI_ADAPTER_DESC1 description;
            CheckHr(adapter->GetDesc1(&description));
            if ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            {
                std::wcout << description.Description << '\n';
                std::ofstream(output / "device.txt") << "vendor_id=" << description.VendorId << "\ndevice_id=" << description.DeviceId << '\n';
                break;
            }
        }
        CheckHr(device.As(&stored_info), "QueryInterface(ID3D12InfoQueue)");
        // No Engine frame loop drains this standalone device's queue. Retain every message until the final fallback poll.
        CheckHr(stored_info->SetMessageCountLimit(UINT64_MAX), "ID3D12InfoQueue::SetMessageCountLimit");
        const auto callback_interface = device.As(&info);
        if (SUCCEEDED(callback_interface))
        {
            CheckHr(info->RegisterMessageCallback(DebugLog::Message, D3D12_MESSAGE_CALLBACK_FLAG_NONE, &log, &cookie),
                "ID3D12InfoQueue1::RegisterMessageCallback");
            registered = true;
            message_transport = "info_queue_callback";
        }
        else
        {
            if (callback_interface != E_NOINTERFACE) CheckHr(callback_interface, "QueryInterface(ID3D12InfoQueue1)");
            message_transport = "info_queue_poll";
        }
        GpuFixture gpu(device.Get());
        TestPipelineMappings(gpu, results);
        TestPipelineRaster(gpu, results);
        gpu.Complete();
        CheckHr(device->GetDeviceRemovedReason());
    }
    catch (const std::exception &error)
    {
        runtime_failed = true;
        results._tests << "EXCEPTION " << error.what() << '\n';
        std::cerr << error.what() << '\n';
    }
    if (registered) info->UnregisterMessageCallback(cookie);
    if (stored_info && !registered)
    {
        try
        {
            const auto count = stored_info->GetNumStoredMessages();
            if (count != stored_info->GetNumStoredMessagesAllowedByRetrievalFilter())
                throw std::runtime_error("Standalone Debug Layer retrieval filter hides messages; validation evidence is incomplete");
            for (UINT64 index = 0; index < count; ++index)
            {
                SIZE_T bytes = 0;
                CheckHr(stored_info->GetMessage(index, nullptr, &bytes), "ID3D12InfoQueue::GetMessage(size)");
                std::vector<unsigned char> storage(bytes);
                auto *message = reinterpret_cast<D3D12_MESSAGE *>(storage.data());
                CheckHr(stored_info->GetMessage(index, message, &bytes), "ID3D12InfoQueue::GetMessage(content)");
                DebugLog::Message(message->Category, message->Severity, message->ID, message->pDescription, &log);
            }
            if (stored_info->GetNumMessagesDiscardedByMessageCountLimit() != 0)
                throw std::runtime_error("Standalone Debug Layer queue discarded messages; validation evidence is incomplete");
        }
        catch (const std::exception &error)
        {
            runtime_failed = true;
            results._tests << "EXCEPTION " << error.what() << '\n';
            std::cerr << error.what() << '\n';
        }
    }
    const bool failed = runtime_failed || results._failures != 0 || log._errors.load() != 0;
    std::ofstream(output / "result.json") << "{\"status\":\"" << (failed ? "FAIL" : "PASS") << "\",\"checks\":" << results._checks
        << ",\"failures\":" << results._failures << ",\"debug_errors\":" << log._errors.load() << ",\"gpu_cases\":" << results._gpu_cases
        << ",\"runtime_failed\":" << (runtime_failed ? "true" : "false") << ",\"gbv\":" << (gbv ? "true" : "false")
        << ",\"message_transport\":\"" << message_transport << '"'
        << "}\n";
    std::cout << (failed ? "FAIL" : "PASS") << " checks=" << results._checks << " failures=" << results._failures
              << " debug_errors=" << log._errors.load() << " GPU-cases=" << results._gpu_cases << '\n';
    return failed ? 1 : 0;
}
