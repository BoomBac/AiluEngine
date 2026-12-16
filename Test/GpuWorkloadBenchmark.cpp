#include "Framework/Common/Log.h"
#include "FrameResourceValidation.h"
#include "BenchmarkGpuQueries.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Profiler.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include <d3dx12.h>
#include "Render/FrameResource.h"
#include "Render/Material.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <set>
#include <thread>

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::RHI::DX12;
using Ailu::Tests::BenchmarkGpuQueries;
namespace
{
    using Clock = std::chrono::steady_clock;
    constexpr u32 kSlots = 3;
    void Require(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
    double Elapsed(Clock::time_point begin) { return std::chrono::duration<double, std::milli>(Clock::now() - begin).count(); }
    struct Options
    {
        std::string _case;
        std::filesystem::path _output, _resources, _shaders;
        u32 _size = 1000, _warmup = 120, _samples = 120, _seed = 17;
        bool _statistics = true, _gbv = false;
    };
    struct Row
    {
        BenchmarkGpuQueries::Result _query;
        double _construct_ms = 0, _build_ms = 0, _compile_ms = 0, _recompile_ms = 0, _execute_ms = 0, _record_ms = 0;
        double _worker_sum_ms = 0, _worker_span_ms = 0, _join_submit_ms = 0;
        Clock::time_point _record_begin{};
        std::array<Clock::time_point, 200> _pass_begin{}, _pass_end{};
        RenderingStatesData _counts{};
        RDG::RenderGraphCompileStats _graph{};
        u64 _frame = 0, _engine_frame = 0, _fence = 0, _completed = 0;
        u32 _expected_draws = 0, _expected_dispatches = 0;
        float _expected_token = 0, _expected_material = 0;
        std::array<float, 4> _pixel{};
    };
    struct Slot
    {
        Microsoft::WRL::ComPtr<ID3D12Resource> _readback;
        u32 _frame = 0;
        bool _pending = false;
    };
    Options Parse(int argc, wchar_t **argv)
    {
        Options options;
        for (int index = 1; index < argc; ++index)
        {
            const std::wstring argument(argv[index]);
            if (argument == L"--no-statistics") { options._statistics = false; continue; }
            if (argument == L"--gbv") { options._gbv = true; continue; }
            Require(index + 1 < argc, "Missing argument value");
            const std::wstring value(argv[++index]);
            if (argument == L"--output") options._output = std::filesystem::absolute(value);
            else if (argument == L"--resources") options._resources = std::filesystem::absolute(value);
            else if (argument == L"--shaders") options._shaders = std::filesystem::absolute(value);
            else if (argument == L"--case")
                for (const auto character: value)
                {
                    Require(character <= 127, "Case ID must be ASCII");
                    options._case.push_back(static_cast<char>(character));
                }
            else
            {
                size_t parsed = 0;
                const auto number = std::stoul(value, &parsed);
                Require(parsed == value.size() && value.front() != L'-' && number <= UINT32_MAX, "Invalid number");
                if (argument == L"--size") options._size = u32(number);
                else if (argument == L"--warmup") options._warmup = u32(number);
                else if (argument == L"--samples") options._samples = u32(number);
                else if (argument == L"--seed") options._seed = u32(number);
                else throw std::runtime_error("Unknown option");
            }
        }
        Require(options._case == "draw.same" || options._case == "draw.pso" || options._case == "draw.material" || options._case == "draw.instanced" ||
                options._case == "pixel" || options._case == "compute.low" || options._case == "compute.high" ||
                options._case == "graph.chain" || options._case == "graph.fanin4" || options._case == "graph.reuse2" ||
                options._case == "graph.imported" || options._case == "graph.parallel.chain", "Unknown GPU workload");
        Require(options._size > 0 && options._size <= 50000 && options._warmup <= 10000 && options._samples > 0 && options._samples <= 10000,
                "Invalid workload bounds");
        Require(!options._case.starts_with("graph.") || (options._size >= 2 && options._size <= 200), "Graph pass count must be2..200");
        Require(!options._output.empty() && !std::filesystem::exists(options._output) && std::filesystem::is_directory(options._resources) &&
                std::filesystem::is_directory(options._shaders), "Fresh output and existing resource/shader directories required");
        return options;
    }
    void CopyPixel(CommandBuffer &command, Texture *texture, Slot &slot)
    {
        command.RequireState(texture, EResourceState::kCopySource);
        auto *native = texture->NativeResource().As<ID3D12Resource>();
        command.RecordNativeCallback([native, &slot](RHICommandBuffer *recording)
        {
            auto *cmd = static_cast<D3DCommandBuffer *>(recording);
            cmd->RetainResource(slot._readback.Get());
            D3D12_TEXTURE_COPY_LOCATION destination{}, source{};
            destination.pResource = slot._readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint.Footprint = {DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 1, 1, 256};
            source.pResource = native;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            const D3D12_BOX box{0, 0, 0, 1, 1, 1};
            cmd->NativeCmdList()->CopyTextureRegion(&destination, 0, 0, 0, &source, &box);
        });
    }
    void CaptureOutput(Texture *texture, const std::filesystem::path &path)
    {
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        auto *native = texture->NativeResource().As<ID3D12Resource>();
        const auto desc = native->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        u64 bytes = 0;
        device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &bytes);
        const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        const auto buffer = CD3DX12_RESOURCE_DESC::Buffer(bytes);
        Microsoft::WRL::ComPtr<ID3D12Resource> readback;
        Require(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                                           nullptr, IID_PPV_ARGS(&readback))), "Full output readback allocation failed");
        auto command = CommandBufferPool::Get("Benchmark full output outside sampling");
        command->RequireState(texture, EResourceState::kCopySource);
        command->RecordNativeCallback([native, readback, footprint](RHICommandBuffer *recording)
        {
            auto *cmd = static_cast<D3DCommandBuffer *>(recording);
            cmd->RetainResource(readback.Get());
            D3D12_TEXTURE_COPY_LOCATION destination{}, source{};
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            source.pResource = native;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            cmd->NativeCmdList()->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        });
        context.ExecuteCommandBufferSync(command);
        CommandBufferPool::Release(command);
        context.WaitForGpu();
        const D3D12_RANGE range{0, SIZE_T(bytes)}, no_write{0, 0};
        u8 *mapped = nullptr;
        Require(SUCCEEDED(readback->Map(0, &range, reinterpret_cast<void **>(&mapped))), "Full output map failed");
        std::ofstream output(path, std::ios::binary);
        for (u32 y = 0; y < desc.Height; ++y)
            output.write(reinterpret_cast<const char *>(mapped + footprint.Offset + u64(y) * footprint.Footprint.RowPitch), desc.Width * 16);
        readback->Unmap(0, &no_write);
        Require(output.good(), "Full output export failed");
    }
    u32 RecordRaster(CommandBuffer &command, const Options &options, const std::vector<Ref<Material>> &materials,
                     RenderTexture *output, u16 width, u16 height)
    {
        command.SetRenderTarget(output);
        command.SetViewport(Rect{0, 0, width, height});
        command.SetScissorRect(Rect{0, 0, width, height});
        const bool instanced = options._case == "draw.instanced";
        const u32 draws = options._case.starts_with("draw.") && !instanced ? options._size : 1;
        for (u32 draw = 0; draw < draws; ++draw)
        {
            const u32 material_id = options._case == "draw.material" ? draw % 64 : 0;
            const u16 pass = options._case == "draw.pso" ? u16(draw % 2) : 0;
            command.DrawProcedural(materials[material_id].get(), pass, 3, instanced ? options._size : 1);
        }
        return draws;
    }
    struct GeometryOracle
    {
        u64 _vertices = 0, _primitives = 0, _fence = 0, _completed = 0;
    };
    GeometryOracle VerifyGeometry(const Options &options, const std::vector<Ref<Material>> &materials,
                                  RenderTexture *output, u16 width, u16 height)
    {
        auto &context = GraphicsContext::Get();
        auto *device = static_cast<D3DContext &>(context).GetDevice();
        Microsoft::WRL::ComPtr<ID3D12QueryHeap> query;
        D3D12_QUERY_HEAP_DESC desc{};
        desc.Type = D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS;
        desc.Count = 1;
        Require(SUCCEEDED(device->CreateQueryHeap(&desc, IID_PPV_ARGS(&query))), "Geometry statistics query unavailable");
        const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        const auto buffer = CD3DX12_RESOURCE_DESC::Buffer(sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS));
        Microsoft::WRL::ComPtr<ID3D12Resource> readback;
        Require(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                                           nullptr, IID_PPV_ARGS(&readback))), "Geometry query readback allocation failed");
        auto command = CommandBufferPool::Get("Benchmark geometry oracle after sampling");
        command->RecordNativeCallback([query](RHICommandBuffer *cmd)
            { static_cast<D3DCommandBuffer *>(cmd)->NativeCmdList()->BeginQuery(query.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0); });
        RecordRaster(*command, options, materials, output, width, height);
        command->RecordNativeCallback([query, readback](RHICommandBuffer *cmd)
        {
            auto *list = static_cast<D3DCommandBuffer *>(cmd)->NativeCmdList();
            list->EndQuery(query.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0);
            list->ResolveQueryData(query.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0, 1, readback.Get(), 0);
        });
        context.ExecuteCommandBufferSync(command);
        const u64 submitted = context.GetFenceValueCPU();
        CommandBufferPool::Release(command);
        context.WaitForGpu();
        const u64 completed = context.GetFenceValueGPU();
        Require(completed != UINT64_MAX && completed >= submitted && SUCCEEDED(device->GetDeviceRemovedReason()), "Geometry query Fence failed");
        const D3D12_RANGE range{0, sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS)}, no_write{0, 0};
        void *mapped = nullptr;
        Require(SUCCEEDED(readback->Map(0, &range, &mapped)), "Geometry query map failed");
        D3D12_QUERY_DATA_PIPELINE_STATISTICS data{};
        std::memcpy(&data, mapped, sizeof(data));
        readback->Unmap(0, &no_write);
        const u64 expected = options._case.starts_with("draw.") ? options._size : 1;
        Require(data.IAVertices == expected * 3 && data.IAPrimitives == expected, "GPU geometry/instance count mismatch");
        return {data.IAVertices, data.IAPrimitives, submitted, completed};
    }
    void Run(const Options &options)
    {
        auto &context = GraphicsContext::Get();
        auto &native = static_cast<D3DContext &>(context);
        auto *device = native.GetDevice();
        // Borrow the existing native fixture queue. Submission and resource lifetimes stay in the production context.
        BenchmarkGpuQueries queries(device, native.GetValidationQueue(), kSlots);
        std::array<Slot, kSlots> slots;
        const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        const auto buffer = CD3DX12_RESOURCE_DESC::Buffer(256);
        for (auto &slot: slots)
            Require(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                                               nullptr, IID_PPV_ARGS(&slot._readback))), "Pixel readback allocation failed");
        const bool graph_case = options._case.starts_with("graph."), compute_case = options._case.starts_with("compute.");
        const bool draw_case = options._case.starts_with("draw.");
        const u16 width = draw_case ? 16 : graph_case ? 64 : u16(options._size);
        const u16 height = draw_case ? 16 : graph_case ? 64 : u16(options._size * 9 / 16);
        Require(width > 0 && height > 0 && width <= 4096 && height <= 4096, "Invalid render dimensions");
        auto shader = Shader::Create((options._shaders / "GpuWorkloadRaster.hlsl").wstring());
        Require(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "Raster shader compilation failed");
        std::vector<Ref<Material>> materials;
        for (u32 index = 0; index < 64; ++index)
        {
            auto material = MakeRef<Material>(shader.get(), "Benchmark material " + std::to_string(index));
            material->SetFloat("_MaterialId", float(index));
            materials.push_back(material);
        }
        auto compute = ComputeShader::Create((options._shaders / "GpuWorkloadCompute.hlsl").wstring());
        Require(compute && compute->Compile(EShaderCompilePolicy::kForceCompile), "Compute shader compilation failed");
        const auto kernel = compute->FindKernel(compute_case ? "Scale" : "Graph0");
        Require(compute->IsKernelValid(kernel), "Compute kernel missing");
        std::array<ComputeShaderKernelId, 5> graph_kernels{};
        for (u32 index = 0; index < graph_kernels.size(); ++index)
        {
            graph_kernels[index] = compute->FindKernel("Graph" + std::to_string(index));
            Require(compute->IsKernelValid(graph_kernels[index]), "Graph kernel missing");
        }
        auto output = RenderTexture::Create(width, height, "Benchmark fixed output", ERenderTargetFormat::kRGBAFloat, false, true, true);
        context.CreateResourceSync(output.get());
        std::vector<Ref<RenderTexture>> imported;
        if (options._case == "graph.imported")
            for (u32 index = 0; index < options._size; ++index)
            {
                auto texture = RenderTexture::Create(width, height, "Benchmark imported " + std::to_string(index),
                                                    ERenderTargetFormat::kRGBAFloat, false, true, true);
                context.CreateResourceSync(texture.get());
                imported.push_back(texture);
            }
        context.EndFrame();
        context.WaitForGpu();
        std::vector<Row> rows(options._warmup + options._samples);
        struct Drain
        {
            GraphicsContext &_context;
            ~Drain() { _context.EndFrame(); _context.WaitForGpu(); }
        } drain{context};
        const auto collect = [&](u32 index)
        {
            auto &slot = slots[index];
            if (!slot._pending) return;
            auto &row = rows[slot._frame];
            const auto deadline = Clock::now() + std::chrono::seconds(30);
            while (context.GetFenceValueGPU() < row._fence)
            {
                Require(SUCCEEDED(device->GetDeviceRemovedReason()), "GPU device removed during readback");
                Require(Clock::now() < deadline, "GPU readback Fence timeout");
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
            row._completed = context.GetFenceValueGPU();
            Require(row._completed != UINT64_MAX, "GPU removed Fence sentinel");
            if (options._statistics) row._query = queries.Collect(index, row._completed);
            const D3D12_RANGE range{0, 16}, no_write{0, 0};
            void *mapped = nullptr;
            Require(SUCCEEDED(slot._readback->Map(0, &range, &mapped)), "Pixel readback map failed");
            std::memcpy(row._pixel.data(), mapped, 16);
            slot._readback->Unmap(0, &no_write);
            const std::array<float, 4> expected{row._expected_token, row._expected_material, compute_case || graph_case ? 0.f : .625f, 1.f};
            Require(row._pixel == expected, "GPU per-frame output/frame-token oracle mismatch");
            slot._pending = false;
        };
        double sample_loop_ms = 0;
        Clock::time_point sample_begin;
        for (u32 frame = 0; frame < rows.size(); ++frame)
        {
            if (frame == options._warmup) sample_begin = Clock::now();
            const u32 slot_index = frame % kSlots;
            collect(slot_index);
            auto &row = rows[frame];
            auto &slot = slots[slot_index];
            row._frame = frame;
            row._engine_frame = context.GetFrameCount();
            row._expected_token = float((options._seed + frame) % 251);
            for (auto &material: materials) material->SetFloat("_Token", row._expected_token);
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            RenderingStates::Reset();
            const auto construct_begin = options._statistics ? Clock::now() : Clock::time_point{};
            RDG::RenderGraph graph;
            if (options._statistics && graph_case) row._construct_ms = Elapsed(construct_begin);
            Texture *result = output.get();
            const auto build_begin = options._statistics ? Clock::now() : Clock::time_point{};
            if (graph_case)
            {
                graph.CreateResource(TextureDesc(1, 1, ERenderTargetFormat::kRGBAFloat), "Reserved handle zero");
                TextureDesc desc(width, height, ERenderTargetFormat::kRGBAFloat);
                desc._is_random_access = desc._is_linear = true;
                std::vector<RDG::RGHandle> handles(options._size);
                std::array<RDG::RGHandle, 2> reused{};
                if (options._case == "graph.reuse2")
                    for (u32 index = 0; index < reused.size(); ++index)
                        reused[index] = graph.CreateResource(desc, "Reused physical resource " + std::to_string(index));
                for (u32 pass = 0; pass < options._size; ++pass)
                {
                    handles[pass] = options._case == "graph.reuse2" ? reused[pass % 2] : options._case == "graph.imported"
                        ? graph.Import(imported[pass].get()) : graph.CreateResource(desc, "Output " + std::to_string(pass));
                    std::array<RDG::RGHandle, 4> inputs{};
                    const u32 input_count = (std::min)(pass, options._case == "graph.fanin4" ? 4u : 1u);
                    for (u32 input = 0; input < input_count; ++input) inputs[input] = handles[pass - input - 1];
                    graph.AddPass("Benchmark pass " + std::to_string(pass), RDG::PassDesc(RDG::EPassType::kCompute),
                        [&, pass, inputs, input_count](RDG::RenderGraphBuilder &builder)
                        {
                            for (u32 input = 0; input < input_count; ++input) builder.Read(inputs[input], EResourceUsage::kReadSRV);
                            handles[pass] = options._case == "graph.reuse2" && pass >= 2
                                ? builder.WriteAfter(handles[pass], EResourceUsage::kWriteUAV) : builder.Write(handles[pass], EResourceUsage::kWriteUAV);
                        },
                        [&, pass, target = handles[pass], inputs, input_count, pass_kernel = graph_kernels[input_count], token = u32(row._expected_token)]
                        (RDG::RenderGraph &rg, CommandBuffer *command, const RenderPassContext &)
                        {
                            if (options._statistics)
                                command->RecordNativeCallback([&row, pass](RHICommandBuffer *) { row._pass_begin[pass] = Clock::now(); });
                            compute->SetInt("_Width", width); compute->SetInt("_Height", height);
                            compute->SetInt("_Token", token);
                            compute->SetTexture(pass_kernel, "_Output", rg.Resolve<Texture>(target));
                            for (u32 input = 0; input < input_count; ++input)
                                compute->SetTexture(pass_kernel, "_Input" + std::to_string(input), rg.Resolve<Texture>(inputs[input]));
                            command->Dispatch(compute.get(), pass_kernel, (width + 7) / 8, (height + 7) / 8, 1);
                            if (options._statistics)
                                command->RecordNativeCallback([&row, pass](RHICommandBuffer *) { row._pass_end[pass] = Clock::now(); });
                        });
                    if (options._case == "graph.reuse2") reused[pass % 2] = handles[pass];
                }
                if (options._statistics) row._build_ms = Elapsed(build_begin);
                const auto compile_begin = options._statistics ? Clock::now() : Clock::time_point{};
                Require(graph.Compile(), "Benchmark graph compile failed");
                if (options._statistics) row._compile_ms = Elapsed(compile_begin);
                row._graph = graph.GetCompileStats();
                const u32 expected_resources = options._case == "graph.reuse2" ? 3 : options._size + 1;
                Require(row._graph._compiled_pass_count == options._size && row._graph._resource_count == expected_resources,
                        "Graph compiled pass/resource count mismatch");
                const auto recompile_begin = options._statistics ? Clock::now() : Clock::time_point{};
                Require(graph.Compile(), "Benchmark graph recompile failed");
                if (options._statistics) row._recompile_ms = Elapsed(recompile_begin);
                std::vector<u32> values(options._size);
                for (u32 pass = 0; pass < options._size; ++pass)
                {
                    u32 value = u32(row._expected_token);
                    for (u32 input = 0; input < (std::min)(pass, options._case == "graph.fanin4" ? 4u : 1u); ++input)
                        value += values[pass - input - 1];
                    values[pass] = value % 251;
                }
                row._expected_token = float(values.back());
                row._expected_dispatches = options._size;
                auto begin = CommandBufferPool::Get("Benchmark graph begin");
                if (options._statistics) begin->RecordNativeCallback([&queries, slot_index, gpu_frame = row._engine_frame](RHICommandBuffer *cmd)
                    { queries.Begin(static_cast<D3DCommandBuffer *>(cmd)->NativeCmdList(), slot_index, gpu_frame); });
                context.ExecuteCommandBufferSync(begin);
                CommandBufferPool::Release(begin);
                const auto execute_begin = options._statistics ? Clock::now() : Clock::time_point{};
                RenderPassContext data{};
                data._view._width = width; data._view._height = height;
                graph.Execute(context, data);
                const auto drain_begin = options._statistics ? Clock::now() : Clock::time_point{};
                // Drain native graph recording without sealing before its pixel/readback consumers.
                context.FlushPendingCommands();
                if (options._statistics)
                {
                    row._join_submit_ms = Elapsed(drain_begin);
                    row._execute_ms = Elapsed(execute_begin);
                    auto first = row._pass_begin[0], last = row._pass_end[0];
                    for (u32 pass = 0; pass < options._size; ++pass)
                    {
                        Require(row._pass_begin[pass] != Clock::time_point{} && row._pass_end[pass] >= row._pass_begin[pass],
                                "Missing graph recording callback");
                        first = (std::min)(first, row._pass_begin[pass]);
                        last = (std::max)(last, row._pass_end[pass]);
                        row._worker_sum_ms += std::chrono::duration<double, std::milli>(row._pass_end[pass] - row._pass_begin[pass]).count();
                    }
                    row._worker_span_ms = std::chrono::duration<double, std::milli>(last - first).count();
                }
                std::set<const void *> physical;
                for (const auto handle: handles)
                {
                    auto *texture = graph.Resolve<Texture>(handle);
                    Require(texture && texture->NativeResource()._res, "Missing graph physical output");
                    physical.insert(texture->NativeResource()._res);
                }
                Require(physical.size() == (options._case == "graph.reuse2" ? 2u : options._size), "Graph physical resource count mismatch");
                result = graph.Resolve<Texture>(handles.back());
                Require(result != nullptr, "Executed graph output missing");
            }
            auto command = CommandBufferPool::Get("Benchmark measured commands");
            if (!graph_case)
            {
                if (options._statistics) command->RecordNativeCallback([&queries, slot_index, gpu_frame = row._engine_frame](RHICommandBuffer *cmd)
                    { queries.Begin(static_cast<D3DCommandBuffer *>(cmd)->NativeCmdList(), slot_index, gpu_frame); });
                if (options._statistics) command->RecordNativeCallback([&row](RHICommandBuffer *) { row._record_begin = Clock::now(); });
                if (compute_case)
                {
                    compute->SetInt("_Width", width); compute->SetInt("_Height", height);
                    compute->SetInt("_Token", u32(row._expected_token));
                    const u32 rounds = options._case == "compute.high" ? 128 : 1;
                    compute->SetInt("_Rounds", rounds);
                    compute->SetTexture(kernel, "_Output", output.get());
                    command->Dispatch(compute.get(), kernel, (width + 7) / 8, (height + 7) / 8, 1);
                    row._expected_dispatches = 1;
                    for (u32 round = 0; round < rounds; ++round) row._expected_token = float((u32(row._expected_token) * 17 + 23) % 251);
                }
                else
                {
                    row._expected_draws = RecordRaster(*command, options, materials, output.get(), width, height);
                    row._expected_material = options._case == "draw.material" ? float((row._expected_draws - 1) % 64) : 0;
                }
                if (options._statistics) row._build_ms = Elapsed(build_begin);
            }
            if (options._statistics && !graph_case)
                command->RecordNativeCallback([&row](RHICommandBuffer *) { row._record_ms = Elapsed(row._record_begin); });
            if (options._statistics) command->RecordNativeCallback([&queries, slot_index](RHICommandBuffer *cmd)
                { queries.End(static_cast<D3DCommandBuffer *>(cmd)->NativeCmdList(), slot_index); });
            CopyPixel(*command, result, slot);
            const auto execute_begin = options._statistics ? Clock::now() : Clock::time_point{};
            context.ExecuteCommandBufferSync(command);
            if (options._statistics && !graph_case) row._execute_ms = Elapsed(execute_begin);
            CommandBufferPool::Release(command);
            row._fence = context.GetFenceValueCPU();
            if (options._statistics) queries.Submitted(slot_index, row._fence, row._fence);
            slot._frame = frame;
            slot._pending = true;
            row._counts = RenderingStates::RenderData();
            Require(row._counts.DrawCall == row._expected_draws && row._counts.DispatchCall == row._expected_dispatches,
                    "Actual Draw/Dispatch count mismatch (PSO missing/skipped)");
            Require(options._case != "draw.pso" || row._counts.GfxPsoBindCount == row._expected_draws, "Alternating PSOs did not emit distinct binds");
            if (frame + 1 == rows.size())
            {
                sample_loop_ms = Elapsed(sample_begin);
                for (u32 index = 0; index < kSlots; ++index) collect(index);
                CaptureOutput(result, options._output / "output.rgba32f");
            }
            graph.EndFrame();
            context.EndFrame();
            FrameResourceManager::Get().FrameCleanup();
        }
        for (u32 index = 0; index < kSlots; ++index) collect(index);
        context.WaitForGpu();
        GeometryOracle geometry;
        if (!graph_case && !compute_case) geometry = VerifyGeometry(options, materials, output.get(), width, height);
        std::ofstream csv(options._output / "gpu-raw.csv");
        csv << "frame_id,engine_frame_id,gpu_frame_id,stage,queue_type,pass_id,slot,query_pair,submit_id,fence_value,completed_value,readback_ready,"
               "frequency,start_tick,pass_start_tick,pass_end_tick,end_tick,build_ms,compile_ms,recompile_ms,execute_cpu_ms,native_record_ms,"
               "submit_cpu_ms,draws,dispatches,pso_binds,pso_lookups,pso_hits,pso_misses,pso_skipped,descriptor_copies,descriptor_binds,"
               "passes,resources,versions,edges,usages,token,material_id,pixel_x,pixel_y,pixel_z,pixel_w,base_vertices,legacy_triangles,"
               "construct_ms,worker_record_sum_ms,worker_record_span_ms,join_submit_wall_ms,record_join_count,record_wait_ms,record_wait_help_ms\n"
            << std::setprecision(17);
        for (const auto &row: rows)
        {
            const auto &query = row._query;
            csv << row._frame << ',' << row._engine_frame << ',' << (options._statistics ? query._frame_id : row._engine_frame) << ','
                << (row._frame < options._warmup ? "warmup" : "sample")
                << ",direct," << (graph_case ? "graph_queue_interval" : compute_case ? "compute_scale" : "raster") << ','
                << row._frame % kSlots << ',';
            if (options._statistics) csv << query._query_pair;
            csv << ',' << (options._statistics ? query._submit_id : row._fence) << ',' << row._fence << ',' << row._completed << ",1,";
            if (options._statistics)
            {
                csv << query._frequency;
                for (const auto tick: query._ticks) csv << ',' << tick;
                csv << ',' << row._build_ms << ',' << row._compile_ms << ',' << row._recompile_ms << ',' << row._execute_ms << ','
                    << (graph_case ? row._counts.CommandRecordingTimeMs : row._record_ms) << ',' << row._counts.CommandSubmissionTimeMs;
            }
            else csv << ",,,,,,,,,,";
            const auto &counts = row._counts;
            csv << ',' << counts.DrawCall << ',' << counts.DispatchCall << ',' << counts.GfxPsoBindCount << ',' << counts.PsoLookupCount
                << ',' << counts.PsoCacheHitCount << ',' << counts.PsoCacheMissCount << ',' << counts.PsoDrawSkippedCount << ','
                << counts.DescriptorCopyCount << ',' << counts.ActualRootSlotBindCount << ',' << row._graph._compiled_pass_count << ','
                << row._graph._resource_count << ',' << row._graph._resource_version_count << ',' << row._graph._dependency_edge_count << ','
                << row._graph._usage_count << ',' << row._expected_token << ',' << row._expected_material;
            for (const auto pixel: row._pixel) csv << ',' << pixel;
            csv << ',' << counts.VertexNum << ',' << counts.TriangleNum;
            if (options._statistics && graph_case)
                csv << ',' << row._construct_ms << ',' << row._worker_sum_ms << ',' << row._worker_span_ms << ',' << row._join_submit_ms;
            else csv << ",,,,";
            csv << ',' << counts._record_join_count << ',';
            if (options._statistics && g_engine_config.enable_graphics_job) csv << counts._record_wait_ms << ',' << counts._record_wait_help_ms;
            else csv << ',';
            csv << '\n';
        }
        const auto luid = device->GetAdapterLuid();
        std::ofstream geometry_json(options._output / "geometry-oracle.json");
        if (graph_case || compute_case) geometry_json << "null\n";
        else geometry_json << "{\"scope\":\"after_sampling_same_draw_packet_generator\",\"ia_vertices\":" << geometry._vertices
            << ",\"ia_primitives\":" << geometry._primitives << ",\"submitted\":" << geometry._fence << ",\"completed\":" << geometry._completed << "}\n";
        std::ofstream(options._output / "result.json") << std::setprecision(17)
            << "{\"status\":\"PASS\",\"case\":\"" << options._case << "\",\"size\":" << options._size << ",\"seed\":" << options._seed
            << ",\"warmup\":" << options._warmup << ",\"samples\":" << options._samples << ",\"width\":" << width << ",\"height\":" << height
            << ",\"statistics\":" << (options._statistics ? "true" : "false") << ",\"gbv\":" << (options._gbv ? "true" : "false")
            << ",\"sample_loop_wall_ms\":" << sample_loop_ms << ",\"parallel_recording\":" << (g_engine_config.enable_graphics_job ? "true" : "false")
            << ",\"worker_count\":" << JobSystem::Get().GetWorkerCount()
            << ",\"transient_written_resources\":"
            << (graph_case ? options._case == "graph.imported" ? 0 : options._case == "graph.reuse2" ? 2 : options._size : 0)
            << ",\"format\":2,\"sample_count\":1,\"present\":false,\"vsync\":false,"
               "\"frame_limit\":null,\"queue\":\"direct\",\"incremental_compile\":\"not_supported; explicit full recompile measured\",\"adapter_luid\":\"0x"
            << std::hex << std::setfill('0') << std::setw(8) << u32(luid.HighPart) << std::setw(8) << luid.LowPart << "\"}\n";
    }
}

int wmain(int argc, wchar_t **argv)
{
    Options options;
    bool initialized = false, failed = false;
    Application app;
    try
    {
        options = Parse(argc, argv);
        std::filesystem::create_directories(options._output);
        std::filesystem::current_path(options._output);
        std::filesystem::create_directories(options._output / "Library");
        std::ofstream(options._output / "Library/AssetDatabase.json") << R"({"assets":[]})";
        std::ofstream(options._output / "Benchmark.ailuproject")
            << R"({"_file_version":1,"_project_name":"GPU Benchmark","_project_guid":"0f38ebbd-0cad-4934-9683-148ff3ea5d0c"})";
        const auto config = options._output / "EngineConfig.json";
        std::ofstream(config) << R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,"isMultiThreadRender":false,
            "enable_graphics_job":false,"_enable_vsync":false,"_enable_async_pso_compilation":false,"_enable_rdc":false,"_enable_pix":false,
            "_enable_d3d12_debug_layer":)"
#if defined(_DEBUG)
            << "true}";
#else
            << "false}";
#endif
        LogMgr::Init();
#if defined(_DEBUG)
        _putenv_s("AILU_D3D12_VALIDATION_REPORT", (options._output / "native-validation.json").string().c_str());
        _putenv_s("AILU_D3D12_GBV", options._gbv ? "1" : "0");
#else
        Require(!options._gbv, "GBV requires the Debug correctness build");
#endif
        Application::SetEngineConfigPath(config.wstring());
        ApplicationInitContext init;
        init._project_file_path = (options._output / "Benchmark.ailuproject").wstring();
        init._runtime_engine_root = options._resources.wstring();
        init._enable_audio = false;
        init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
        ApplicationDesc desc;
        desc._window_width = desc._gameview_width = desc._window_height = desc._gameview_height = 64;
        Require(app.Initialize(desc, init) == 0, "GPU benchmark application initialization failed");
        initialized = true;
        Profiler::Initialize();
        app.SetMultiThreadRendering(false);
        g_engine_config.enable_graphics_job = options._case == "graph.parallel.chain";
        Run(options);
    }
    catch (const std::exception &error)
    {
        failed = true;
        std::cerr << error.what() << '\n';
        if (!options._output.empty() && std::filesystem::is_directory(options._output))
            std::ofstream(options._output / "failure.txt") << error.what() << '\n';
    }
    if (initialized)
    {
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        app.Finalize();
    }
    return failed ? 1 : 0;
}
