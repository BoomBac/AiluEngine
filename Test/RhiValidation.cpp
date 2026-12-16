#include "FrameResourceValidation.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "RHI/DX12/D3DContext.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "RhiDescriptorValidation.h"
#include "RhiLegacyRTLeaseValidation.h"
#include "RhiSceneSubmissionBoundaryValidation.h"
#include "RhiRenderConfigBoundaryValidation.h"
#include "RhiImguiFramePayloadValidation.h"
#include "RhiQueuedResourceOwnerValidation.h"
#include "RhiBindlessLifetimeValidation.h"
#include "RhiDescriptorWorkerValidation.h"
#include "RhiDescriptorImguiValidation.h"
#include "RhiFramePoolValidation.h"
#include "RhiPerformanceValidation.h"
#include "RhiSubmissionStress.h"
#include "RhiStateCorrectnessValidation.h"
#include "RhiDxrSyncValidation.h"
#include "RhiStateLifetimeValidation.h"
#include "RhiStateOverlayValidation.h"
#include "RhiCommandPacketValidation.h"
#include "RhiStreamingFrameValidation.h"
#include "RhiLegacyFormatGpuValidation.h"
#include "RhiHistoricalTextureValidation.h"
#include "GraphicsAnalyzerFormatValidation.h"
#include "GraphicsAnalyzerFullFrameValidation.h"
#include "GraphicsAnalyzerIntegerBcValidation.h"
#include "VolumeTexturePreviewValidation.h"
#include "GraphicsAnalyzerVolumeValidation.h"
#include "RhiTexturePoolValidation.h"
#include "RhiTextureIntegrationValidation.h"
#include "RhiTextureCpuValidation.h"
#include "RhiBufferReadbackValidation.h"
#include "RhiBufferPoolValidation.h"
#include "RhiUploadPageValidation.h"
#include "RhiMemoryRepresentationDiagnostic.h"
#include "RhiGpuHeapValidation.h"
#include "RhiGpuHeapTelemetryValidation.h"
#include "RhiGpuHeapLifetimeValidation.h"
#include "RhiGpuHeapActivationValidation.h"
#include "RhiGpuHeapProductionValidation.h"
#include "RhiGpuHeapShapeValidation.h"
#include "RhiBufferDynamicValidation.h"
#include "GeometryBindingSnapshotValidation.h"
#include "GizmoDynamicGeometryValidation.h"
#include "GeometryCaptureCostDiagnostic.h"
#include "DrawCapturePrototypeDiagnostic.h"
#include "GeometrySnapshotCacheValidation.h"
#include "RhiViewIntegrationValidation.h"
#include "RhiViewMipmapValidation.h"
#include "RhiBindingIntegrationValidation.h"
#include "RhiBindingGraphicsUavValidation.h"
#include "RhiBindingLibraryValidation.h"
#include "RhiDeviceValidation.h"
#include "RhiSkyCubemapValidation.h"
#include "RhiColorOnlyValidation.h"
#include "RhiCloudCompositeValidation.h"
#include "RhiPixWindowValidation.h"
#include "RhiRenderGraphValidation.h"
#include "GraphicsAnalyzerCaptureValidation.h"
#include "CapturedTextureNativeValidation.h"
#include "RhiBusinessBridgeValidation.h"
#include "NullBufferBindingValidation.h"
#include "RhiLensFlareCBufferValidation.h"
#include <atomic>
#include <chrono>
#include <d3d12sdklayers.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

using namespace Ailu;
using namespace Ailu::Render;
// Template-only test pool uses the same real frame counter as the Engine's non-exported pool helper.
namespace Ailu::Render::FrameHelper
{
    u64 GetFrameCout() { return GraphicsContext::Get().GetFrameCount(); }
}
namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    struct Options
    {
        std::wstring _case;
        std::wstring _render_cpu_case;
        std::filesystem::path _output;
        u32 _seed = 17u;
        u32 _iterations = 12u;
        u32 _warmup = 30u;
        bool _gbv = false;
        bool _statistics = true;
    };

    Options ParseOptions(int argc, wchar_t **argv)
    {
        Options options;
        for (int index = 1; index < argc; ++index)
        {
            const std::wstring argument(argv[index]);
            if (argument == L"--no-statistics")
            {
                options._statistics = false;
                continue;
            }
            if (argument == L"--gbv")
            {
                options._gbv = true;
                continue;
            }
            Require(index + 1 < argc, "Option requires a value");
            const std::wstring value(argv[++index]);
            if (argument == L"--case") options._case = value;
            else if (argument == L"--render-cpu-case") options._render_cpu_case = value;
            else if (argument == L"--output")
                options._output = value;
            else if (argument == L"--seed" || argument == L"--iterations" || argument == L"--warmup")
            {
                size_t parsed = 0u;
                const auto number = std::stoul(value, &parsed);
                Require(parsed == value.size() && number <= UINT32_MAX && value.front() != L'-', "Invalid integer");
                if (argument == L"--seed") options._seed = static_cast<u32>(number);
                else if (argument == L"--warmup")
                    options._warmup = static_cast<u32>(number);
                else
                    options._iterations = static_cast<u32>(number);
            }
            else
                throw std::runtime_error("Unknown option");
        }
        Require(options._case == L"RG-UAV" || options._case == L"RESIZE-CHURN" || options._case == L"FRAME-POOL" ||
                        options._case == L"FRAME-SLOT" || options._case == L"FRAME-INTER" || options._case == L"RT-LEASE" ||
                        options._case == L"SCENE-BOUNDARY" ||
                        options._case == L"IMGUI-PAYLOAD" || options._case == L"QUEUED-OWNERS" || options._case == L"BASE-01" ||
                        options._case == L"BASE-02" || options._case == L"BASE-03" || options._case == L"BASE-04" || options._case == L"BASE-05" ||
                        options._case == L"BASE-06" || options._case == L"BASE-07" || options._case == L"BASE-08" || options._case == L"CREATE-SCENES" ||
                        options._case == L"PERF-COMPUTE" || options._case == L"PERF-RESIZE" || options._case == L"DESC-RING" ||
                        options._case == L"DESC-BINDLESS" || options._case == L"DESC-WORKER" || options._case == L"DESC-IMGUI" ||
                        options._case == L"STATE-CORRECTNESS" || options._case == L"STATE-LIFETIME" ||
                        options._case == L"STATE-NATIVE-CONTROL" || options._case == L"STATE-OVERLAY" ||
                        options._case == L"STATE-SUBMIT-FAILURE" || options._case == L"RG-IMPORT" || options._case == L"CMD-WORKER" ||
                        options._case == L"CMD-FLUSH" || options._case == L"CMD-STREAMING" ||
                        options._case == L"CMD-POSTSUBMIT" || options._case == L"CMD-RESIZE-STOP" || options._case == L"FORMAT-LEGACY" ||
                        options._case == L"TEXTURE-POOL" || options._case == L"TEXTURE-INTEGRATION" || options._case == L"TEXTURE-CPU" ||
                        options._case == L"UPLOAD-PAGE" || options._case == L"MEMORY-REPRESENTATION" ||
                        options._case == L"BUFFER-READBACK" || options._case == L"BUFFER-POOL" ||
                        options._case == L"BUFFER-DYNAMIC" || options._case == L"GEOMETRY-VERSIONS" || options._case == L"DRAW-CAPTURE-PROTOTYPE" ||
                        options._case == L"GPU-HEAP-NATIVE" || options._case == L"GPU-HEAP-TELEMETRY" || options._case == L"GPU-HEAP-STRESS" ||
                        options._case == L"GPU-HEAP-LIFETIME" ||
                        options._case == L"GPU-HEAP-ACTIVATION" || options._case == L"GPU-HEAP-PRODUCTION" ||
                        options._case == L"VIEW-INTEGRATION" || options._case == L"VIEW-MIPMAP" || options._case == L"BIND-INTEGRATION" ||
                        options._case == L"BIND-GRAPHICS-UAV" || options._case == L"BIND-LIBRARY" || options._case == L"DEVICE-INTEGRATION" ||
                        options._case == L"SKY-CUBEMAP" || options._case == L"COLOR-ONLY" || options._case == L"PIX-MULTIWINDOW" ||
                        options._case == L"RG-CONTRACT" || options._case == L"BUSINESS-BRIDGE" || options._case == L"RG-STATIC" ||
                        options._case == L"BIND-NULL" || options._case == L"LENSFLARE-CBUFFER" || options._case == L"GRAPHICS-CAPTURE" ||
                        options._case == L"CAPTURED-TEXTURE" || options._case == L"GRAPHICS-FULL-FRAME" ||
                        options._case == L"FORMAT-PREVIEW" || options._case == L"INTEGER-BC" ||
                        options._case == L"VOLUME-PREVIEW-AUDIT" || options._case == L"VOLUME-PREVIEW",
                "Unknown case");
        Require(options._render_cpu_case.empty() || options._case == L"CREATE-SCENES", "--render-cpu-case requires --case CREATE-SCENES");
        const u32 max_iterations = options._case == L"STATE-LIFETIME" ? 100000u : 10000u;
        Require(!options._output.empty() && options._iterations > 0u && options._iterations <= max_iterations, "Invalid output/iterations");
        Require(options._warmup <= 10000u, "Warmup exceeds 10000 frames");
        if (options._case >= L"BASE-02" && options._case <= L"BASE-05")
            Require(options._iterations == 1u, "State/descriptor risk probes require --iterations 1; repeat them in fresh processes");
        options._output = std::filesystem::absolute(options._output);
        Require(!std::filesystem::exists(options._output), "Use a fresh output directory");
        return options;
    }

    // A scoped capture preserves errors through frame drains and teardown on callback and polling runtimes.
    struct ValidationLog
    {
        std::atomic<u32> _errors{0u};
        std::mutex _mutex;
        std::ofstream _stream;

        static void CALLBACK OnMessage(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id, LPCSTR description, void *context)
        {
            auto &log = *static_cast<ValidationLog *>(context);
            if (severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++log._errors;
            std::lock_guard lock(log._mutex);
            log._stream << static_cast<u32>(severity) << ',' << id << ',' << description << '\n' << std::flush;
        }
    };

    class ValidationApplication final : public Application
    {
    public:
        using Application::BeginFrame;
        using Application::EndFrame;
        using Application::OnEvent;
    };

    void WaitForCapture(ImageCaptureSessionId session)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (;;)
        {
            ImageCaptureService::Tick();
            const auto status = ImageCaptureService::GetStatus(session);
            if (status._state == EImageCaptureState::kFailed) throw std::runtime_error(status._error);
            if (status._state == EImageCaptureState::kCompleted)
            {
                Require(status._completed_frame_count == 1u, "Capture count mismatch");
                return;
            }
            Require(std::chrono::steady_clock::now() < deadline, "Capture timed out");
            std::this_thread::yield();
        }
    }

    void RunGraph(ValidationApplication &app, const Options &options)
    {
        auto &context = GraphicsContext::Get();
        auto shader = ComputeShader::Create((std::filesystem::path(Application::GetWorkingPath()) / "RhiValidation.hlsl").wstring());
        Require(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "Fixture shader compilation failed");
        const auto fill = shader->FindKernel("Fill"), consume = shader->FindKernel("Consume");
        Require(shader->IsKernelValid(fill) && shader->IsKernelValid(consume), "Fixture kernel missing");
        std::ofstream observations(options._output / "observations.csv");
        observations << "iteration,engine_frame,width,height,seed,passes,resources,source_id,output_id,submitted,completed,frame_wall_ms\n";
        RDG::RenderGraph graph;
        for (u32 iteration = 0u; iteration < options._iterations; ++iteration)
        {
            const auto started = std::chrono::steady_clock::now();
            app.BeginFrame();
            const bool alternate = options._case == L"RESIZE-CHURN" && ((iteration + options._seed) & 1u) != 0u;
            const u16 width = alternate ? 127u : 63u, height = alternate ? 65u : 33u;
            if (options._case == L"RESIZE-CHURN")
            {
                // Apply at the same safe boundary as RenderPipeline, after the preceding frame's command drain.
                context.ResizeSwapChain(app.GetWindow().GetNativeWindowPtr(), width, height);
                context.ApplyPendingSwapChainResizes();
                auto *backbuffer = RenderTexture::WindowBackBuffer(&app.GetWindow());
                Require(backbuffer && backbuffer->Width() == width && backbuffer->Height() == height, "Swapchain resize did not apply");
                const auto native_desc = backbuffer->NativeResource().As<ID3D12Resource>()->GetDesc();
                Require(native_desc.Width == width && native_desc.Height == height, "Native backbuffer size mismatch");
            }
            Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
            // Zero is the existing RG invalid handle; keep the tested handles nonzero on the first graph.
            graph.CreateResource(TextureDesc(1u, 1u, ERenderTargetFormat::kRGBAFloat), "Reserved");
            TextureDesc texture_desc(width, height, ERenderTargetFormat::kRGBAFloat);
            texture_desc._is_random_access = true;
            texture_desc._is_linear = true;
            Ref<RenderTexture> imported;
            if (options._case == L"RG-IMPORT") imported = RenderTexture::Create(texture_desc, "M2 imported texture");
            auto source = imported ? graph.Import(imported.get()) : graph.CreateResource(texture_desc, "RhiBaselineSource");
            auto output = graph.CreateResource(texture_desc, "RhiBaselineOutput");
            graph.AddPass(
                    "RhiBaselineFill", RDG::PassDesc(RDG::EPassType::kCompute),
                    [&](RDG::RenderGraphBuilder &builder) { source = builder.Write(source, EResourceUsage::kWriteUAV); },
                    [&, source, width, height, iteration](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
                    {
                        shader->SetInt("_Width", width);
                        shader->SetInt("_Height", height);
                        shader->SetInt("_Seed", static_cast<i32>(options._seed % 251u));
                        shader->SetInt("_Iteration", iteration);
                        shader->SetTexture(fill, "_Output", pass_graph.Resolve<Texture>(source));
                        cmd->Dispatch(shader.get(), fill, (width + 7u) / 8u, (height + 7u) / 8u, 1u);
                    });
            graph.AddPass(
                    "RhiBaselineConsume", RDG::PassDesc(RDG::EPassType::kCompute),
                    [&](RDG::RenderGraphBuilder &builder)
                    {
                        builder.Read(source, EResourceUsage::kReadSRV);
                        output = builder.Write(output, EResourceUsage::kWriteUAV);
                    },
                    [&, source, output, width, height](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
                    {
                        shader->SetTexture(consume, "_Input", pass_graph.Resolve<Texture>(source));
                        shader->SetTexture(consume, "_Output", pass_graph.Resolve<Texture>(output));
                        cmd->Dispatch(shader.get(), consume, (width + 7u) / 8u, (height + 7u) / 8u, 1u);
                    });
            ImageCaptureSessionId session = 0u;
            graph.AddPass(
                    "RhiBaselineReadback", RDG::PassDesc(RDG::EPassType::kCopy),
                    [output](RDG::RenderGraphBuilder &builder) { builder.Read(output, EResourceUsage::kCopySrc); },
                    [&, output, iteration](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
                    {
                        ImageCaptureSequenceDesc capture;
                        capture._output_directory = (options._output / std::format("frame_{:04}", iteration)).wstring();
                        capture._file_prefix = "rg_uav";
                        session = ImageCaptureService::CaptureOnce(*cmd, pass_graph.Resolve<Texture>(output), {}, capture);
                        Require(session != 0u, "Capture request failed");
                    });
            Require(graph.Compile(), "RenderGraph compile failed");
            const auto stats = graph.GetCompileStats();
            Require(stats._compiled_pass_count == 3u, "Unexpected compiled pass count");
            RenderPassContext data{};
            data._view._width = width;
            data._view._height = height;
            graph.Execute(context, data);
            if (imported) Require(graph.Export(source) == imported.get(), "RenderGraph import/export lost native owner");
            // Drain all recorded pass packets while graph and shader owners are still alive. No ImGui/Renderer entry is needed.
            context.EndFrame();
            const u64 submitted = context.GetFenceValueCPU();
            context.WaitForFence(submitted);
            Require(context.GetFenceValueGPU() >= submitted, "Submission fence did not complete");
            WaitForCapture(session);
            auto *source_texture = graph.Resolve<Texture>(source);
            auto *output_texture = graph.Resolve<Texture>(output);
            Require(source_texture && output_texture && source_texture != output_texture, "Pool aliased active resources");
            Require(source_texture->Width() == width && output_texture->Height() == height, "Pooled texture size mismatch");
            const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            observations << iteration << ',' << context.GetFrameCount() - 1u << ',' << width << ',' << height << ',' << options._seed << ','
                         << stats._compiled_pass_count << ',' << stats._resource_count << ',' << source_texture->ID() << ',' << output_texture->ID() << ','
                         << submitted << ',' << context.GetFenceValueGPU() << ',' << elapsed << '\n'
                         << std::flush;
            graph.EndFrame();
            FrameResourceManager::Get().FrameCleanup();
            app.EndFrame();
        }
        context.WaitForGpu();
    }
}// namespace

int wmain(int argc, wchar_t **argv)
{
#if !defined(_DEBUG)
    std::cerr << "RhiValidation requires a Debug build.\n";
    return 2;
#endif
    if (argc == 2 && std::wstring(argv[1]) == L"--help")
    {
        std::cout << "RhiValidation --case RG-UAV|RESIZE-CHURN|FRAME-POOL|FRAME-SLOT|FRAME-INTER|BASE-01..08|CREATE-SCENES|PERF-COMPUTE|PERF-RESIZE\n"
                     "  Descriptor gates: DESC-RING|DESC-BINDLESS|DESC-WORKER|DESC-IMGUI; state gate: STATE-CORRECTNESS; packets: CMD-WORKER\n"
                     "  Graphics Analyzer metadata gate: GRAPHICS-CAPTURE\n"
                     "  Captured texture pixel/lifetime gate: CAPTURED-TEXTURE\n"
                     "  Automatic full-frame texture history gate: GRAPHICS-FULL-FRAME\n"
                     "  Common texture format live/captured gate: FORMAT-PREVIEW\n"
                     "  Integer exact pick / BC typed preview gate: INTEGER-BC\n"
                     "  Existing volume preview analytic audit: VOLUME-PREVIEW-AUDIT\n"
                     "  Graphics Analyzer exact 3D boundary / voxel gate: VOLUME-PREVIEW\n"
                     "  Opt-in native memory representation diagnosis: MEMORY-REPRESENTATION (report=DIAGNOSTIC_ONLY; 1GiB per separate arm)\n"
                     "  --seed 17 --iterations N --output NEW_DIRECTORY [--gbv] [--warmup 30] [--no-statistics]\n"
                     "  CREATE-SCENES --render-cpu-case render.cpu.prepare.1k creates one deterministic CPU rendering fixture.\n"
                     "BASE-02..05 require --iterations 1. PASS=0, FAIL=1, CLI error=2, EXPECTED_FAIL=3.\n";
        return 0;
    }
    Options options;
    try
    {
        options = ParseOptions(argc, argv);
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 2;
    }
    std::filesystem::create_directories(options._output);
    std::filesystem::current_path(options._output);
    const auto project = options._output / "RhiValidation.ailuproject", config = options._output / "EngineConfig.json";
    std::ofstream(project) << R"({"_file_version":1,"_project_name":"RHI Validation","_project_guid":"68625c12-eec4-4afc-a5d3-5861b4c0b00b"})";
    std::ofstream(config) << R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,
        "isMultiThreadRender":false,"enable_graphics_job":false,"_enable_d3d12_debug_layer":true,
        "_enable_rdc":false,"_enable_pix":)" << (options._case == L"PIX-MULTIWINDOW" ? "true}" : "false}");
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    LogMgr::Init();
    pow2::Assert::SetLoggingHandler();
    InstallCrashHandler();
    Application::SetEngineConfigPath(config.wstring());
    std::shared_ptr<void> memory_diagnostic_failure_lease;
    ValidationApplication app;
    ValidationLog validation;
    validation._stream.open(options._output / "debug_messages.log");
    std::unique_ptr<RHI::DX12::D3DDebugMessageCapture> message_capture;
    const bool is_render_cpu_fixture = options._case == L"CREATE-SCENES" && !options._render_cpu_case.empty();
    std::weak_ptr<void> page_shutdown_lease;
    bool initialized = false, callback_registered = false, complete_message_evidence = false, failed = false, expected_failure = false;
    std::string message_transport = "unavailable";
    try
    {
        if (options._case == L"PIX-MULTIWINDOW")
            Require(PIXLoadLatestWinPixGpuCapturerLibrary() != nullptr, "PIX capturer unavailable before D3D12 debug initialization");
        Microsoft::WRL::ComPtr<ID3D12Debug> debug;
        Require(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))), "D3D12 debug layer unavailable");
        debug->EnableDebugLayer();
        if (options._gbv)
        {
            Microsoft::WRL::ComPtr<ID3D12Debug1> debug1;
            Require(SUCCEEDED(debug.As(&debug1)), "GPU based validation unavailable");
            debug1->SetEnableGPUBasedValidation(TRUE);
        }
        ApplicationInitContext init;
        init._project_file_path = project.wstring();
        init._enable_audio = false;
        // CPU fixtures save their Scene, Materials, and asset database explicitly. Batch mode keeps AssetSystem::Finalize
        // from serializing the large fixture again during each shutdown drain; EngineRuntime still performs full teardown.
        init._batch = is_render_cpu_fixture;
        init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
        const auto source_engine = std::filesystem::path(Application::GetAiluRoot()) / "Engine";
        const auto fixture_engine = options._output / "Engine";
        const auto engine_resources = fixture_engine / "Res";
        const auto shader_headers = std::filesystem::path("Inc/Render");
        std::filesystem::create_directories(fixture_engine / shader_headers);
        for (const char *header : {"ShaderInterop.h", "ShaderFeatureInterop.h", "ShaderInteropTypes.h"})
            std::filesystem::copy_file(source_engine / shader_headers / header, fixture_engine / shader_headers / header);
        std::filesystem::copy(source_engine / "Res", engine_resources, std::filesystem::copy_options::recursive);
        init._runtime_engine_root = engine_resources.wstring();
        ApplicationDesc desc;
        desc._window_width = desc._gameview_width = 64u;
        desc._window_height = desc._gameview_height = 64u;
        Require(app.Initialize(desc, init) == 0, "Application initialization failed");
        initialized = true;
        Profiler::Initialize();
        app.SetMultiThreadRendering(false);
        auto &native = static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get());
        Microsoft::WRL::ComPtr<ID3D12InfoQueue> info_queue;
        Require(SUCCEEDED(native.GetDevice()->QueryInterface(IID_PPV_ARGS(&info_queue))), "D3D12 debug message queue unavailable");
        info_queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, false);
        info_queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, false);
        message_capture = std::make_unique<RHI::DX12::D3DDebugMessageCapture>(
                native.GetDevice(), native.DebugMessagePreservation(), ValidationLog::OnMessage, &validation);
        callback_registered = message_capture->UsesCallback();
        message_transport = message_capture->Transport();
        if (options._case == L"RT-LEASE")
            Tests::RunLegacyRTLeaseValidation(options._output);
        else if (options._case == L"SCENE-BOUNDARY")
        {
            Tests::RunSceneSubmissionBoundaryValidation(app, options._output);
            Tests::RunRenderConfigBoundaryValidation(app, options._output);
        }
        else if (options._case == L"IMGUI-PAYLOAD")
            Tests::RunImguiFramePayloadValidation(app, options._output);
        else if (options._case == L"QUEUED-OWNERS")
            Tests::RunQueuedResourceOwnerValidation(app, options._output);
        else if (options._case == L"RG-CONTRACT") Tests::RunRenderGraphValidation(options._output);
        else if (options._case == L"GRAPHICS-CAPTURE") Tests::RunGraphicsAnalyzerCaptureValidation(options._output);
        else if (options._case == L"CAPTURED-TEXTURE") Tests::RunCapturedTextureNativeValidation(options._output);
        else if (options._case == L"GRAPHICS-FULL-FRAME") Tests::RunGraphicsAnalyzerFullFrameValidation(options._output);
        else if (options._case == L"FORMAT-PREVIEW") Tests::RunGraphicsAnalyzerFormatValidation(options._output);
        else if (options._case == L"INTEGER-BC") Tests::RunGraphicsAnalyzerIntegerBcValidation(options._output);
        else if (options._case == L"VOLUME-PREVIEW-AUDIT") Tests::RunVolumeTexturePreviewValidation(options._output);
        else if (options._case == L"VOLUME-PREVIEW") Tests::RunGraphicsAnalyzerVolumeValidation(options._output);
        else if (options._case == L"RG-STATIC") Tests::RunRenderGraphStaticValidation(options._output, options._iterations);
        else if (options._case == L"BUSINESS-BRIDGE") Tests::RunBusinessBridgeValidation(options._output);
        else if (options._case == L"BIND-NULL") Tests::RunNullBufferBindingValidation(options._output);
        else if (options._case == L"LENSFLARE-CBUFFER") Tests::RunLensFlareCBufferValidation(options._output);
        else if (options._case == L"TEXTURE-POOL") Tests::RunTexturePoolValidation(options._output);
        else if (options._case == L"TEXTURE-CPU") Tests::RunTextureCpuValidation(options._output);
        else if (options._case == L"TEXTURE-INTEGRATION") Tests::RunTextureIntegrationValidation(options._output);
        else if (options._case == L"BUFFER-READBACK") Tests::RunBufferReadbackValidation(options._output, options._iterations);
        else if (options._case == L"UPLOAD-PAGE") page_shutdown_lease = Tests::RunUploadPageValidation(options._seed, options._output);
        else if (options._case == L"MEMORY-REPRESENTATION")
            Tests::MemoryRepresentationDiagnostic::Run(options._output, memory_diagnostic_failure_lease);
        else if (options._case == L"GPU-HEAP-TELEMETRY") Tests::GpuHeapTelemetryValidation::RunTelemetry(options._seed, options._output);
        else if (options._case == L"GPU-HEAP-STRESS") Tests::GpuHeapTelemetryValidation::RunStress(options._seed, options._iterations, options._output);
        else if (options._case == L"GPU-HEAP-NATIVE") Tests::RunGpuHeapValidation(options._seed, options._output);
        else if (options._case == L"GPU-HEAP-LIFETIME") Tests::RunGpuHeapLifetimeValidation(options._seed, options._output);
        else if (options._case == L"GPU-HEAP-ACTIVATION") Tests::RunGpuHeapActivationValidation(options._seed, options._output);
        else if (options._case == L"GPU-HEAP-PRODUCTION")
        {
            Tests::RunGpuHeapProductionValidation(options._seed, options._output);
            Tests::GpuHeapShapeValidation::RunGpuHeapShapeValidation(options._seed, options._output);
        }
        else if (options._case == L"BUFFER-POOL") Tests::RunBufferPoolValidation(options._output);
        else if (options._case == L"GEOMETRY-VERSIONS")
        {
            Tests::RunGeometryBindingSnapshotValidation(options._output);
            Tests::RunGeometrySnapshotCacheValidation(options._output);
            Tests::RunGizmoDynamicGeometryValidation(app, options._output);
            if (std::getenv("AILU_GEOMETRY_CAPTURE_COST") != nullptr)
                Tests::RunGeometryCaptureCostDiagnostic(options._output);
        }
        else if (options._case == L"DRAW-CAPTURE-PROTOTYPE")
            Tests::DrawCapturePrototype::Run(options._output);
        else if (options._case == L"BUFFER-DYNAMIC") Tests::RunBufferDynamicValidation(options._output);
        else if (options._case == L"VIEW-INTEGRATION") Tests::RunViewIntegrationValidation(options._output);
        else if (options._case == L"VIEW-MIPMAP") Tests::RunViewMipmapValidation(options._output);
        else if (options._case == L"BIND-INTEGRATION") Tests::RunBindingIntegrationValidation(options._output);
        else if (options._case == L"BIND-GRAPHICS-UAV") Tests::RunBindingGraphicsUavValidation(options._output);
        else if (options._case == L"BIND-LIBRARY") Tests::RunBindingLibraryValidation(options._output);
        else if (options._case == L"DEVICE-INTEGRATION") Tests::RunDeviceValidation(app, options._output, options._iterations);
        else if (options._case == L"PIX-MULTIWINDOW") Tests::RunPixWindowValidation(app, options._output);
        else if (options._case == L"SKY-CUBEMAP") Tests::RunSkyCubemapValidation(app, options._output);
        else if (options._case == L"COLOR-ONLY")
        {
            Tests::RunColorOnlyValidation(app, options._output);
            Tests::RunCloudCompositeValidation(options._output);
        }
        else if (options._case == L"FORMAT-LEGACY")
        {
            Tests::RunLegacyFormatGpu(options._output);
            Tests::RunHistoricalTextureValidation(options._output);
        }
        else if (options._case == L"FRAME-POOL") Tests::RunFramePool(options._seed, options._iterations, options._output);
        else if (options._case == L"FRAME-SLOT") Tests::RunFrameSlotValidation(app, options._output);
        else if (options._case == L"FRAME-INTER") Tests::RunFrameInterValidation(app, options._output);
        else if (options._case == L"BASE-01")
            Tests::RunSubmissionBaseline(options._seed, options._iterations, options._output);
        else if (options._case == L"BASE-02" || options._case == L"BASE-03")
            Tests::RunStateBaseline(options._case == L"BASE-03", options._output);
        else if (options._case == L"STATE-CORRECTNESS")
        {
            Tests::RunStateCorrectness(options._output);
            Tests::RunDxrSyncValidation(options._output);
        }
        else if (options._case == L"STATE-LIFETIME")
            Tests::RunStateLifetime(options._iterations, options._output);
        else if (options._case == L"STATE-NATIVE-CONTROL")
            Tests::RunNativeStateControl(options._output);
        else if (options._case == L"STATE-OVERLAY")
            Tests::RunStateOverlay(options._seed, options._output);
        else if (options._case == L"STATE-SUBMIT-FAILURE")
            Tests::RunSubmissionFailure(options._output);
        else if (options._case == L"CMD-WORKER")
            Tests::RunCommandPacketWorker(app, options._seed, options._iterations, options._output);
        else if (options._case == L"CMD-FLUSH")
            Tests::RunCommandFlushPrefixIntegration(app, options._output);
        else if (options._case == L"CMD-STREAMING")
            Tests::RunStreamingFrameValidation(app, options._output);
        else if (options._case == L"CMD-POSTSUBMIT")
            Tests::RunCommandPostSubmitFailure(options._seed, options._output);
        else if (options._case == L"CMD-RESIZE-STOP")
            Tests::RunCommandResizeStop(app, options._iterations, options._output);
        else if (options._case == L"BASE-04" || options._case == L"BASE-05")
            Tests::RunDescriptorBaseline(options._case == L"BASE-05", options._seed, options._output);
        else if (options._case == L"DESC-RING")
        {
            Tests::RunRingApiChecks(options._output);
            for (const bool reverse : {false, true})
            {
                const auto directory = options._output / (reverse ? "reverse" : "forward");
                std::filesystem::create_directories(directory);
                Tests::RunDescriptorBaseline(false, options._seed, directory, reverse);
            }
        }
        else if (options._case == L"DESC-BINDLESS")
        {
            Tests::RunBindlessLimits(options._output);
            Tests::RunBindlessResourceRename(options._seed, options._output);
            for (const bool reverse : {false, true})
            {
                const auto directory = options._output / (reverse ? "reverse" : "forward");
                std::filesystem::create_directories(directory);
                Tests::RunDescriptorBaseline(true, options._seed, directory, reverse);
            }
            Tests::RunBindlessTextureChurn(options._iterations, options._output);
        }
        else if (options._case == L"DESC-WORKER")
            Tests::RunDescriptorWorkerStop(app, options._iterations, options._output);
        else if (options._case == L"DESC-IMGUI")
            Tests::RunDescriptorImgui(options._output);
        else if (options._case == L"BASE-06" || options._case == L"BASE-07")
            Tests::RunStateChurn(options._case == L"BASE-07", options._iterations, options._output);
        else if (options._case == L"BASE-08")
            Tests::RunAsyncResize(options._iterations, options._output);
        else if (options._case == L"CREATE-SCENES")
        {
            if (options._render_cpu_case.empty())
                Tests::CreatePerformanceScenes(options._output);
            else
            {
                String case_id;
                case_id.reserve(options._render_cpu_case.size());
                for (wchar_t character : options._render_cpu_case) case_id.push_back(static_cast<char>(character));
                std::cout << "[CPU_RENDER_FIXTURE] generation begin case=" << case_id << std::endl;
                Tests::CreateRenderCpuBenchmarkScene(options._output, case_id, options._seed);
                std::cout << "[CPU_RENDER_FIXTURE] generation end case=" << case_id << std::endl;
            }
        }
        else if (options._case == L"PERF-COMPUTE" || options._case == L"PERF-RESIZE")
        {
            // The per-frame probe owns the exclusive capture. Whole-process evidence remains incomplete after this handoff.
            message_capture->Finish();
            message_capture.reset();
            callback_registered = false;
            message_transport = "initialization_and_performance_frame_probe";
            Tests::RunComputePerformance(
                    options._seed, options._iterations, options._warmup, options._statistics, options._case == L"PERF-RESIZE", options._output,
                    [&] { app.BeginFrame(); }, [&] { app.EndFrame(); });
        }
        else
            RunGraph(app, options);
    }
    catch (const Tests::BaselineExpectedFailure &finding)
    {
        std::cerr << finding.what() << '\n';
        std::ofstream(options._output / "finding.txt") << finding.what() << '\n';
        expected_failure = true;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        std::ofstream(options._output / "failure.txt") << error.what() << '\n';
        failed = true;
    }
    const auto report_cleanup_failure = [&](const std::exception &error)
    {
        std::cerr << "Validation cleanup: " << error.what() << '\n';
        std::ofstream(options._output / "cleanup-failure.txt", std::ios::app) << error.what() << '\n';
        if (!failed)
            std::ofstream(options._output / "failure.txt") << error.what() << '\n';
        failed = true;
    };
    if (initialized)
    {
        auto &context = GraphicsContext::Get();
        bool drain_packets = true;
#if defined(_DEBUG)
        drain_packets = !static_cast<RHI::DX12::D3DContext &>(context).ValidationSubmissionStopped();
#endif
        try
        {
            // A failed Worker is sticky: abort/join it instead of appending a second throwing terminal during cleanup.
            if (failed || !drain_packets)
                context.SetMultiThreadRendering(false);
            else
                context.EndFrame(); // Keep the normal successful-path packet drain oracle.
        }
        catch (const std::exception &error)
        {
            report_cleanup_failure(error);
            try { context.SetMultiThreadRendering(false); }
            catch (const std::exception &stop_error) { report_cleanup_failure(stop_error); }
        }
        try { context.WaitForGpu(); }
        catch (const std::exception &error) { report_cleanup_failure(error); }
        if (is_render_cpu_fixture)
            std::cout << "[CPU_RENDER_FIXTURE] finalization begin" << std::endl;
        try { app.Finalize(); }
        catch (const std::exception &error) { report_cleanup_failure(error); }
        if (is_render_cpu_fixture)
            std::cout << "[CPU_RENDER_FIXTURE] finalization end" << std::endl;
    }
    if (options._case == L"UPLOAD-PAGE")
    {
        const bool retired = page_shutdown_lease.expired() && RHI::DX12::GpuResourceManager::Get() == nullptr;
        std::ofstream(options._output / "page-shutdown.json") << "{\"lease_expired\":" << (retired ? "true" : "false") << "}\n";
        if (!retired) { std::cerr << "PAGE shutdown retained an unfenced slice owner\n"; failed = true; }
    }
    if (message_capture)
    {
        try { message_capture->Finish(); complete_message_evidence = true; }
        catch (const std::exception &error)
        {
            report_cleanup_failure(error);
        }
    }
    failed |= validation._errors.load() != 0u;
    std::string case_name;
    for (const auto character: options._case) case_name.push_back(static_cast<char>(character));
    const char *status = failed                                                         ? "FAIL"
                         : expected_failure                                             ? "EXPECTED_FAIL"
                         : (options._case == L"BASE-06" || options._case == L"BASE-07") ? "BASELINE"
                                                                                        : "PASS";
    std::ofstream(options._output / "result.json") << "{\"case_id\":\"" << case_name << "\",\"descriptor_cache\":\"shared\""
                                                   << ",\"descriptor_rename_exhaustion\":true"
                                                   << ",\"status\":\"" << status << "\",\"seed\":" << options._seed
                                                   << ",\"iterations\":" << options._iterations
                                                   << ",\"build_config\":\"Debug\",\"validation\":{\"debug_layer\":true,\"gpu_based_validation\":"
                                                   << (options._gbv ? "true" : "false") << ",\"errors\":" << validation._errors.load()
                                                   << ",\"complete_callback_evidence\":" << (callback_registered ? "true" : "false")
                                                   << ",\"complete_message_evidence\":" << (complete_message_evidence ? "true" : "false")
                                                   << ",\"message_transport\":\"" << message_transport << "\"}}\n";
    std::cout << "RhiValidation " << status << " errors=" << validation._errors.load() << '\n';
    return failed ? 1 : expected_failure ? 3 : 0;
}
