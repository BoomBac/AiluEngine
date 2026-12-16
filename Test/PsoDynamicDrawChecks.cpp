#include "Render/GraphicsContext.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "Render/Shader.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::RHI::DX12;

static void Check(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

void TestPsoDynamicDraws(const std::filesystem::path &output)
{
    const auto source = output / "dynamic_draw.hlsl";
    {
        std::ofstream file(source, std::ios::binary);
        file << "//info begin\n//pass begin::\n//name: Dynamic\n//vert: VS\n//pixel: PS\n"
                "//pass end::\n//info end\n"
                "float4 VS(uint id:SV_VertexID):SV_POSITION {"
                "float2 p[6]={float2(-1,-1),float2(-1,1),float2(1,-1),float2(1,1),float2(-1,1),float2(-1,1)};"
                "return float4(p[id],0,1);}\nfloat4 PS():SV_TARGET{return 1;}\n";
        Check(file.good(), "Write dynamic draw shader");
    }
    auto shader = Shader::Create(source.wstring());
    GraphicsPipelineStateInitializer state;
    state._p_vertex_shader = state._p_pixel_shader = shader.get();
    state._raster_state._cull_mode = ECullMode::kNone;
    state._depth_stencil_state._b_depth_write = false;
    state._depth_stencil_state._depth_test_func = ECompareFunc::kLessEqual;
    state._rt_state._color_rt_num = 1;
    state._rt_state._color_rt[0] = EALGFormat::kALGFormatR8G8B8A8_UNORM;
    state._rt_state._depth_rt = EALGFormat::kALGFormatD24S8_UINT;
    const auto make_pso = [](const GraphicsPipelineStateInitializer &initializer)
    {
        const auto request = GraphicsPipelineStateObject::BuildRequest(initializer);
        Check(request != nullptr, "Dynamic draw request is ready");
        auto pso = GraphicsPipelineStateObject::Create(request);
        GraphicsContext::Get().CreateResourceSync(pso.get());
        Check(GraphicsPipelineStateMgr::AddPSO(pso) == pso.get(), "Unique dynamic draw PSO");
        return pso;
    };
    auto topology_pso = make_pso(state);
    auto strip_state = state;
    strip_state._topology = ETopology::kTriangleStrip;
    Check(GraphicsPipelineStateObject::BuildRequest(strip_state)->_key == topology_pso->Hash(),
          "List and strip share native identity");
    auto writer_state = state;
    writer_state._blend_state._color_mask = static_cast<EColorMask>(0);
    writer_state._depth_stencil_state._depth_test_func = ECompareFunc::kAlways;
    writer_state._depth_stencil_state._b_front_stencil = true;
    writer_state._depth_stencil_state._stencil_test_func = ECompareFunc::kAlways;
    writer_state._depth_stencil_state._stencil_test_pass_op = EStencilOp::kReplace;
    auto writer_pso = make_pso(writer_state);
    auto reader_state = writer_state;
    reader_state._blend_state = state._blend_state;
    reader_state._depth_stencil_state._stencil_test_func = ECompareFunc::kEqual;
    reader_state._depth_stencil_state._stencil_test_pass_op = EStencilOp::kKeep;
    auto reader_pso = make_pso(reader_state);
    reader_state._depth_stencil_state._stencil_ref_value = 2;
    const auto reader_request = GraphicsPipelineStateObject::BuildRequest(reader_state);
    Check(reader_request->_key == reader_pso->Hash() &&
              GraphicsPipelineStateMgr::Get().FindReadyPSO(*reader_request) == reader_pso.get(),
          "Stencil reference shares the same cached native PSO");

    auto *device = static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice();
    constexpr u32 kWidth = 96, kHeight = 64;
    D3D12_RESOURCE_DESC texture{};
    texture.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texture.Width = kWidth; texture.Height = kHeight; texture.DepthOrArraySize = 1; texture.MipLevels = 1;
    texture.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    texture.SampleDesc.Count = 1;
    texture.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    ComPtr<ID3D12Resource> color, depth, readback;
    Check(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture,
        D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&color))), "Create dynamic color target");
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    u64 readback_size = 0;
    device->GetCopyableFootprints(&texture, 0, 1, 0, &footprint, nullptr, nullptr, &readback_size);
    texture.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    texture.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    Check(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture,
        D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr, IID_PPV_ARGS(&depth))), "Create dynamic depth target");
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = readback_size; buffer.Height = 1; buffer.DepthOrArraySize = 1; buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1; buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    Check(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "Create dynamic readback");
    D3D12_DESCRIPTOR_HEAP_DESC descriptors{};
    descriptors.NumDescriptors = 1; descriptors.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    ComPtr<ID3D12DescriptorHeap> rtv_heap, dsv_heap;
    Check(SUCCEEDED(device->CreateDescriptorHeap(&descriptors, IID_PPV_ARGS(&rtv_heap))), "Create dynamic RTV heap");
    descriptors.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    Check(SUCCEEDED(device->CreateDescriptorHeap(&descriptors, IID_PPV_ARGS(&dsv_heap))), "Create dynamic DSV heap");
    const auto rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    const auto dsv = dsv_heap->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(color.Get(), nullptr, rtv);
    device->CreateDepthStencilView(depth.Get(), nullptr, dsv);
    CommandCustom draws;
    draws._func = [&](RHICommandBuffer *rhi)
    {
        auto *native = static_cast<D3DCommandBuffer *>(rhi)->NativeCmdList();
        auto &recording = rhi->RecordingContext();
        const float clear[4]{};
        native->ClearRenderTargetView(rtv, clear, 0, nullptr);
        native->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, 1, 0, 0, nullptr);
        native->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        const auto region = [&](u32 x, u32 y, u32 width)
        {
            const D3D12_VIEWPORT viewport{float(x), float(y), float(width), 32, 0, 1};
            const D3D12_RECT scissor{LONG(x), LONG(y), LONG(x + width), LONG(y + 32)};
            native->RSSetViewports(1, &viewport);
            native->RSSetScissorRects(1, &scissor);
        };
        for (u32 tile = 0; tile < 3; ++tile)
        {
            region(tile * 32, 0, 32);
            recording.ConfigureTopology(tile == 1 ? ETopology::kTriangleStrip : ETopology::kTriangle);
            topology_pso->Bind(rhi, BindParams{});
            // Last list includes a degenerate triangle; stale strip topology would still cover the full quad.
            native->DrawInstanced(tile == 0 ? 3 : tile == 1 ? 4 : 6, 1, 0, 0);
        }
        region(0, 32, 96);
        recording.ConfigureTopology(ETopology::kTriangleStrip);
        writer_pso->Bind(rhi, BindParams{});
        // Independent stencil oracle: seed every bottom pixel with native ref=2, bypassing the engine ref cache.
        native->OMSetStencilRef(2);
        native->DrawInstanced(4, 1, 0, 0);
        for (u32 tile = 0; tile < 3; ++tile)
        {
            region(tile * 32, 32, 32);
            recording.ConfigureStencilReference(tile == 1 ? 2 : 1);
            reader_pso->Bind(rhi, BindParams{});
            native->DrawInstanced(4, 1, 0, 0);
        }
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {color.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                              D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE};
        native->ResourceBarrier(1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION destination{}, source_location{};
        destination.pResource = readback.Get(); destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = footprint;
        source_location.pResource = color.Get(); source_location.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        native->CopyTextureRegion(&destination, 0, 0, 0, &source_location, nullptr);
    };
    GraphicsContext::Get().SubmitGpuCommandSync(&draws);
    GraphicsContext::Get().WaitForGpu();
    void *mapped = nullptr;
    const D3D12_RANGE range{0, static_cast<SIZE_T>(readback_size)};
    Check(SUCCEEDED(readback->Map(0, &range, &mapped)), "Map dynamic draw readback");
    const auto *pixels = static_cast<const u8 *>(mapped) + footprint.Offset;
    std::array<u32, 6> white{};
    std::ofstream image(output / "dynamic_draw.ppm", std::ios::binary);
    image << "P6\n96 64\n255\n";
    for (u32 y = 0; y < kHeight; ++y)
        for (u32 x = 0; x < kWidth; ++x)
        {
            const auto *pixel = pixels + y * footprint.Footprint.RowPitch + x * 4;
            if (pixel[0] > 240) ++white[(y / 32) * 3 + x / 32];
            image.write(reinterpret_cast<const char *>(pixel), 3);
        }
    readback->Unmap(0, nullptr);
    Check(white[0] > 450 && white[0] < 580 && white[1] == 1024 && white[2] == white[0],
          "List-strip-list actual raster coverage");
    Check(white[3] == 0 && white[4] == 1024 && white[5] == 0, "Stencil ref 1-2-1 actual raster coverage");
    std::ofstream report(output / "dynamic_draw.json");
    report << "{\"status\":\"passed\",\"white_pixels\":[";
    for (size_t index = 0; index < white.size(); ++index) report << (index ? "," : "") << white[index];
    report << "]}\n";
    std::cout << "Dynamic draw pixels PASS: list-strip-list and stencil 1-2-1\n";
}
