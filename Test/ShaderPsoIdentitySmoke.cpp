#include "Render/ShaderBindingLayout.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/Log.h"
#include "Render/GraphicsContext.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/ShaderArtifactCache.h"
#include "Render/ShaderNameRegistry.h"
#include "RHI/DX12/D3DShader.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DGraphicsPipelineState.h"
#include <d3d12sdklayers.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <thread>
#include <type_traits>
#include <unordered_set>
#include <vector>

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::RHI::DX12;

void TestPsoDynamicDraws(const std::filesystem::path &output);
void TestPsoAsyncGpuPaths(const std::filesystem::path &output);

static ID3D12InfoQueue *s_info_queue = nullptr;

static bool ReportNativeErrors()
{
    if (s_info_queue == nullptr) return false;
    bool failed = false;
    for (u64 index = 0; index < s_info_queue->GetNumStoredMessagesAllowedByRetrievalFilter(); ++index)
    {
        SIZE_T size = 0;
        s_info_queue->GetMessage(index, nullptr, &size);
        Vector<u8> bytes(size);
        auto *message = reinterpret_cast<D3D12_MESSAGE *>(bytes.data());
        if (SUCCEEDED(s_info_queue->GetMessage(index, message, &size)) &&
            message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
        {
            failed = true;
            std::cerr << "D3D12 " << message->ID << ": " << message->pDescription << '\n';
        }
    }
    return failed;
}

static LONG WINAPI RecordNativeFailure(EXCEPTION_POINTERS *exception)
{
    const auto code = exception->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_BREAKPOINT || code == EXCEPTION_ACCESS_VIOLATION) ReportNativeErrors();
    return EXCEPTION_CONTINUE_SEARCH;
}

struct NativeDiagnostics
{
    ComPtr<ID3D12InfoQueue> _queue;
    void *_handler = nullptr;
    NativeDiagnostics()
    {
        static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice()->QueryInterface(IID_PPV_ARGS(&_queue));
        s_info_queue = _queue.Get();
        if (_queue != nullptr)
        {
            _queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, false);
            _queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, false);
        }
        _handler = AddVectoredExceptionHandler(1, RecordNativeFailure);
    }
    ~NativeDiagnostics()
    {
        RemoveVectoredExceptionHandler(_handler);
        s_info_queue = nullptr;
    }
};

static void Require(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

static void TestShaderNameRegistrySharedState()
{
    auto &property_registry = ShaderPropertyRegistry::Get();
    const String seed_name = "ShaderPsoIdentitySmoke.SharedRegistry.Seed";
    const ShaderPropertyId seed_id = property_registry.Intern(seed_name);
    Require(seed_id != kInvalidShaderPropertyId, "Direct property registry Intern allocates a valid ID");

    const String property_value_name = "ShaderPsoIdentitySmoke.SharedRegistry.PropertyInfo";
    const ShaderPropertyInfo property_info(property_value_name, "Registry Property", EShaderPropertyType::kFloat, Vector4f::kZero);
    const ShaderPropertyId property_id = property_registry.Intern(property_value_name);
    Require(property_info._property_id == property_id && property_registry.GetName(property_id) == property_value_name,
            "Engine ShaderPropertyInfo constructor shares the EXE property registry state");

    const String resource_name = "ShaderPsoIdentitySmoke.SharedRegistry.BindResource";
    const ShaderBindResourceInfo resource_info(kCBufferAttribute, 0u, 0u, resource_name);
    const ShaderPropertyId resource_id = property_registry.Intern(resource_name);
    Require(resource_info._property_id == resource_id && property_registry.GetName(resource_id) == resource_name,
            "Engine ShaderBindResourceInfo constructor shares the EXE property registry state");

    const String resolved_name = "ShaderPsoIdentitySmoke.SharedRegistry.Resolve";
    RenderPropertyIds::LazyId lazy_id;
    const ShaderPropertyId resolved_id = RenderPropertyIds::Resolve(lazy_id, resolved_name);
    Require(resolved_id == property_registry.Intern(resolved_name) && property_registry.GetName(resolved_id) == resolved_name,
            "Engine RenderPropertyIds Resolve shares the EXE property registry state");
    Require(property_registry.GetName(kInvalidShaderPropertyId).empty(), "Invalid property ID resolves to the empty name");
    Require(ShaderBindResourceInfo::s_reversed_res_name.contains("SceneStatetBuffer"),
            "Exported reserved-name set retains its historical spelling for external consumers");

    auto &kernel_registry = ComputeShaderKernelRegistry::Get();
    const String missing_kernel = "ShaderPsoIdentitySmoke.SharedRegistry.MissingKernel";
    Require(kernel_registry.Find(missing_kernel) == kInvalidComputeShaderKernelId,
            "Missing compute kernel retains the invalid sentinel");
    Require(kernel_registry.GetName(kInvalidComputeShaderKernelId).empty(), "Invalid compute kernel ID resolves to an empty name");
    const String kernel_name = "ShaderPsoIdentitySmoke.SharedRegistry.Kernel";
    const ComputeShaderKernelId kernel_id = kernel_registry.Intern(kernel_name);
    Require(kernel_id != kInvalidComputeShaderKernelId && kernel_registry.Find(kernel_name) == kernel_id &&
                kernel_registry.GetName(kernel_id) == kernel_name,
            "Compute kernel can be interned after a missing lookup");
}

static void TestCpuObjectShaderIdentity()
{
    constexpr size_t kShaderCount = 96u;
    std::vector<std::unique_ptr<Shader>> shaders;
    std::unordered_set<ObjectId> shader_ids;
    shaders.reserve(kShaderCount);
    shader_ids.reserve(kShaderCount);
    for (size_t shader_index = 0u; shader_index < kShaderCount; ++shader_index)
    {
        auto shader = std::make_unique<Shader>();
        const ObjectId shader_id = shader->ID();
        Require(shader_id != 0u && shader_ids.insert(shader_id).second, "Default Shader instances have unique nonzero ObjectIds");
        Require(ObjectRegister::Get().Find(shader_id) == shader.get() && ObjectRegister::Get().Alive(shader.get()),
                "Default Shader identity is registered under its immutable ObjectId");
        shaders.emplace_back(std::move(shader));
    }
    const ObjectId destroyed_id = shaders.back()->ID();
    Shader *destroyed_shader = shaders.back().get();
    shaders.pop_back();
    Require(ObjectRegister::Get().Find(destroyed_id) == nullptr && !ObjectRegister::Get().Alive(destroyed_shader),
            "Destroyed Shader identity is removed from ObjectRegister");

    Shader shader;
    CommandRecordingContext recording;
    recording.ConfigureShader(&shader, 9u, 0x80000001u);
    Require(recording._current_shader == &shader && recording._current_shader_id == shader.ID() &&
                recording._current_pass_index == 9u && recording._current_variant_hash == 0x80000001u && recording._is_pso_dirty,
            "ConfigureShader preserves a pass and variant above legacy packed ranges");
    recording._is_pso_dirty = false;
    recording.ConfigureShader(&shader, 31u, UINT32_MAX);
    Require(recording._current_pass_index == 31u && recording._current_variant_hash == UINT32_MAX && recording._is_pso_dirty,
            "ConfigureShader preserves high pass index and full-width variant hash");
    auto transient_shader = std::make_unique<Shader>();
    recording.ConfigureShader(transient_shader.get(), 9u, UINT32_MAX);
    transient_shader.reset();
    recording.ConfigureShader(nullptr, 31u, UINT32_MAX);
    Require(recording._current_shader == nullptr && recording._current_shader_id == 0u,
            "ConfigureShader clears a destroyed shader without reading its stale pointer");
}

struct RegistryProbe
{
    u32 _value = 0;
    u8 _hash = 0;
    void Hash(u8 value) { _hash = value; }
    u8 Hash() const { return _hash; }
    bool operator==(const RegistryProbe &other) const { return _value == other._value; }
};

static void TestRegistrySnapshots()
{
    using Registry = PipelineStateHash<RegistryProbe>;
    static_assert(!std::is_reference_v<decltype(Registry::Get(u8{}))>);
    RegistryProbe initial;
    Registry::GenHash(initial);
    const auto captured = Registry::Get(0);
    std::jthread writer([]
    {
        for (u32 value = 1; value < 256; ++value)
        {
            RegistryProbe state;
            state._value = value;
            Registry::GenHash(state);
        }
    });
    writer.join();
    Require(captured._value == 0 && captured._hash == 0, "Registry snapshot survives concurrent vector growth");
    Require(Registry::Get(255)._value == 255, "Last u8 state remains representable");
    RegistryProbe overflow;
    overflow._value = 256;
    bool rejected = false;
    try { Registry::GenHash(overflow); }
    catch (const std::length_error &) { rejected = true; }
    Require(rejected && Registry::Get(0)._value == 0, "Registry overflow rejects without wrapping");
}

static void TestContentIdentity()
{
    GraphicsShaderVariantArtifact artifact;
    artifact._vertex_shader._byte_code = {1, 2, 3};
    artifact._pixel_shader._byte_code = {4, 5, 6};
    artifact._root_signature_blob = {7, 8, 9};
    ShaderResourceBindingArtifact first;
    first._name = "First";
    first._bind_slot = 1;
    ShaderResourceBindingArtifact second = first;
    second._name = "Second";
    artifact._bindings = {first, second};
    const auto original = BuildGraphicsShaderContentIdentity(artifact);
    auto reordered = artifact;
    std::reverse(reordered._bindings.begin(), reordered._bindings.end());
    reordered._bindings[0]._property_id = 99;
    reordered._header._artifact_key = 123;
    reordered._root_signature_hash = 456;
    Require(BuildGraphicsShaderContentIdentity(reordered) == original, "Content ignores order/request/runtime IDs");
    auto changed = artifact;
    changed._vertex_shader._byte_code[0] ^= 1;
    Require(BuildGraphicsShaderContentIdentity(changed)._vertex_shader != original._vertex_shader,
            "VS content identity");
    changed = artifact;
    changed._pixel_shader._byte_code[0] ^= 1;
    Require(BuildGraphicsShaderContentIdentity(changed)._pixel_shader != original._pixel_shader, "PS content identity");
    changed = artifact;
    changed._geometry_shader._byte_code = {1};
    Require(BuildGraphicsShaderContentIdentity(changed)._has_geometry_shader, "Optional GS presence");
    changed = artifact;
    changed._root_signature_blob[0] ^= 1;
    Require(BuildGraphicsShaderContentIdentity(changed)._root_signature != original._root_signature,
            "Root blob identity");
    changed = artifact;
    changed._bindings[0]._name = "Renamed";
    Require(BuildGraphicsShaderContentIdentity(changed)._binding_layout != original._binding_layout,
            "Binding name ABI");
    changed = artifact;
    changed._bindings[0]._buffer_offset = 16;
    Require(BuildGraphicsShaderContentIdentity(changed)._binding_layout != original._binding_layout,
            "Binding offset ABI");
    changed = artifact;
    changed._per_camera_slot = 2;
    Require(BuildGraphicsShaderContentIdentity(changed)._binding_layout != original._binding_layout,
            "Special slot ABI");
    changed = artifact;
    changed._pixel_shader._byte_code.clear();
    Require(!BuildGraphicsShaderContentIdentity(changed)._has_pixel_shader, "Absent pixel stage marker");
    const auto mutate_binding = [&](auto change)
    {
        auto edited = artifact;
        change(edited._bindings[0]);
        Require(BuildGraphicsShaderContentIdentity(edited)._binding_layout != original._binding_layout,
                "Each binding ABI field participates in identity");
    };
    mutate_binding([](auto &binding) { binding._resource_type = 1; });
    mutate_binding([](auto &binding) { binding._resource_slot = 1; });
    mutate_binding([](auto &binding) { binding._bind_slot = 2; });
    mutate_binding([](auto &binding) { binding._register_space = 1; });
    mutate_binding([](auto &binding) { binding._buffer_size = 16; });
    mutate_binding([](auto &binding) { binding._array_size = 2; });
    mutate_binding([](auto &binding) { binding._bind_flag = 1; });
    mutate_binding([](auto &binding) { binding._constant_buffer_size = 16; });
    mutate_binding([](auto &binding) { binding._root_constant_buffer_name = "Parent"; });
    changed = artifact;
    changed._per_material_slot = 1;
    Require(BuildGraphicsShaderContentIdentity(changed)._binding_layout != original._binding_layout,
            "Material buffer slot participates");
    changed = artifact;
    changed._per_scene_slot = 1;
    Require(BuildGraphicsShaderContentIdentity(changed)._binding_layout != original._binding_layout,
            "Scene buffer slot participates");
}

static void Write(const std::filesystem::path &path, const String &text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    Require(static_cast<bool>(file << text), "Write isolated Shader fixture");
}

static String Source(const String &member, const String &value)
{
    return "//info begin\n//pass begin::\n//name: Snapshot\n//vert: VS\n//pixel: PS\n"
           "//pass end::\n//info end\ncbuffer CBufferPerMaterialData:register(b1){float4 " + member + ";};\n"
           "float4 VS(float3 p:POSITION):SV_POSITION{return float4(p,1);}\n"
           "float4 PS():SV_TARGET{return " + member + "+" + value + ";}\n";
}

static void TestSnapshots(const wchar_t *project_path, const wchar_t *output_path,
                          const wchar_t *engine_res_root_path = nullptr)
{
    const auto output = std::filesystem::absolute(output_path);
    std::filesystem::create_directories(output);
    const auto engine_res_root = engine_res_root_path != nullptr
                                     ? std::filesystem::path(engine_res_root_path)
                                     : std::filesystem::path(Application::GetAiluRoot()) / "Engine/Res";
    LogMgr::Init();
    InstallCrashHandler();
    ComPtr<ID3D12Debug> debug_controller;
    Require(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_controller))), "DX12 debug layer available");
    debug_controller->EnableDebugLayer();
    Write(output / "engine_config.json",
          R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,
             "MaxRenderObjectPerTask":512,"isMultiThreadRender":false,"enable_graphics_job":false,
             "EnableCpuStateBatchedSubmission":true,"EnableIncrementalGraphicsBinding":true,
             "_enable_d3d12_debug_layer":true,"_enable_rdc":false,"_enable_pix":false})");
    Application::SetAppCachePath((output / "cache").wstring());
    Application::SetEngineConfigPath((output / "engine_config.json").wstring());
    Application app;
    ApplicationInitContext context;
    context._project_file_path = project_path;
    context._runtime_engine_root = engine_res_root.wstring();
    context._graphics_mode = EApplicationGraphicsMode::kOffscreen;
    context._enable_audio = false;
    context._batch = true;
    context._render_width = context._render_height = 64;
    ApplicationDesc desc;
    Require(app.Initialize(desc, context) == 0, "Offscreen graphics initialization");
    app.SetMultiThreadRendering(false);
    GraphicsContext::Get().EndFrame();
    GraphicsContext::Get().WaitForGpu();
    try
    {
        {
            NativeDiagnostics diagnostics;
            TestPsoAsyncGpuPaths(output);
            TestPsoDynamicDraws(output);
            const auto source = output / "snapshot.hlsl";
            Write(source, Source("_Value", "0.25"));
            auto shader = Shader::Create(source.wstring());
            auto *native_shader = static_cast<D3DShader *>(shader.get());
            const auto first = native_shader->CaptureGraphicsSnapshot(0, 0);
            Require(first != nullptr && first->_root_signature != nullptr, "Compile publishes native snapshot");
            const auto before_load = ShaderArtifactCache::Get().Stats()._compiled_variant_count.load();
            auto loaded = Shader::Create(source.wstring());
            const auto hydrated = static_cast<D3DShader *>(loaded.get())->CaptureGraphicsSnapshot(0, 0);
            Require(hydrated != nullptr && hydrated->_content == first->_content, "Artifact and compile content agree");
            Require(hydrated->_root_signature == first->_root_signature, "Equal root bytes share the native pool entry");
            Require(ShaderArtifactCache::Get().Stats()._compiled_variant_count == before_load,
                    "Warm artifact avoids compile");
            GraphicsPipelineStateInitializer pso_state;
            pso_state._p_vertex_shader = pso_state._p_pixel_shader = shader.get();
            const auto initial_request = GraphicsPipelineStateObject::BuildRequest(pso_state);
            Require(initial_request != nullptr, "Owned canonical request builds from ready snapshot");
            const auto initial_key = initial_request->_key;
            {
                const auto explicit_desc = initial_request->_pipeline_desc;
                const auto equivalent = GraphicsPipelineStateObject::BuildRequest(pso_state, explicit_desc);
                Require(equivalent != nullptr && equivalent->_key == initial_key &&
                            equivalent->_canonical_bytes == initial_request->_canonical_bytes,
                        "M11 public descriptor adapter preserves the legacy native key and canonical bytes");
                const auto create_changed = [&](const RHI::GraphicsPipelineDesc &pipeline_desc)
                {
                    auto request = GraphicsPipelineStateObject::BuildRequest(pso_state, pipeline_desc);
                    Require(request != nullptr && request->_key != initial_key && request->_canonical_bytes != initial_request->_canonical_bytes,
                            "M11 explicit static state changes the complete persistent identity");
                    Require(request->_key == HashPsoBytes(request->_canonical_bytes), "M11 explicit request key hashes its owned complete bytes");
                    auto pso = GraphicsPipelineStateObject::Create(request);
                    GraphicsContext::Get().CreateResourceSync(pso.get());
                    pso->WaitForCompilation();
                    Require(pso->IsCompilationComplete() && pso->Hash() == request->_key,
                            "M11 explicit request creates an actual native pipeline without mutating identity");
                    return std::static_pointer_cast<const D3DGraphicsPsoRequest>(request);
                };
                auto changed = explicit_desc;
                changed._rasterizer._front_face = RHI::EFrontFace::kCounterClockwise;
                const auto front_face = create_changed(changed);
                Require(front_face->_native.RasterizerState.FrontCounterClockwise == TRUE,
                        "M11 explicit front face reaches native raster state");
                changed = explicit_desc;
                changed._depth_stencil._stencil_enabled = true;
                changed._depth_stencil._stencil_read_mask = 0x3cu;
                changed._depth_stencil._stencil_write_mask = 0x7au;
                changed._depth_stencil._front = {RHI::ECompareFunc::kEqual, RHI::EStencilOp::kZero,
                                                RHI::EStencilOp::kReplace, RHI::EStencilOp::kIncrementClamp};
                changed._depth_stencil._back = {RHI::ECompareFunc::kNotEqual, RHI::EStencilOp::kInvert,
                                               RHI::EStencilOp::kDecrementClamp, RHI::EStencilOp::kDecrementWrap};
                const auto stencil = create_changed(changed);
                const auto &native_stencil = stencil->_native.DepthStencilState;
                Require(native_stencil.StencilEnable && native_stencil.StencilReadMask == 0x3cu && native_stencil.StencilWriteMask == 0x7au,
                        "M11 explicit stencil enable and read/write masks reach native state");
                Require(native_stencil.FrontFace.StencilFunc == D3D12_COMPARISON_FUNC_EQUAL &&
                            native_stencil.FrontFace.StencilFailOp == D3D12_STENCIL_OP_ZERO &&
                            native_stencil.FrontFace.StencilDepthFailOp == D3D12_STENCIL_OP_REPLACE &&
                            native_stencil.FrontFace.StencilPassOp == D3D12_STENCIL_OP_INCR_SAT &&
                            native_stencil.BackFace.StencilFunc == D3D12_COMPARISON_FUNC_NOT_EQUAL &&
                            native_stencil.BackFace.StencilFailOp == D3D12_STENCIL_OP_INVERT &&
                            native_stencil.BackFace.StencilDepthFailOp == D3D12_STENCIL_OP_DECR_SAT &&
                            native_stencil.BackFace.StencilPassOp == D3D12_STENCIL_OP_DECR,
                        "M11 all independent front/back stencil operations reach the actual native request");
                changed = explicit_desc;
                changed._render_targets._color_count = 2;
                changed._render_targets._colors[1] = changed._render_targets._colors[0];
                changed._blend[0]._enabled = true;
                changed._blend[1]._enabled = true;
                changed._blend[1]._src_color = changed._blend[1]._dst_color = RHI::EBlendFactor::kOne;
                changed._blend[1]._color_op = RHI::EBlendOp::kMax;
                changed._blend[1]._alpha_op = RHI::EBlendOp::kMin;
                changed._blend[1]._write_mask = RHI::EColorWriteMask::kRed | RHI::EColorWriteMask::kBlue;
                const auto mrt = create_changed(changed);
                Require(mrt->_native.NumRenderTargets == 2 && mrt->_native.BlendState.IndependentBlendEnable &&
                            mrt->_native.BlendState.RenderTarget[0].BlendOp == D3D12_BLEND_OP_ADD &&
                            mrt->_native.BlendState.RenderTarget[1].BlendOp == D3D12_BLEND_OP_MAX &&
                            mrt->_native.BlendState.RenderTarget[1].BlendOpAlpha == D3D12_BLEND_OP_MIN &&
                            mrt->_native.BlendState.RenderTarget[1].RenderTargetWriteMask ==
                                (D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_BLUE),
                        "M11 MRT color/alpha blending and arbitrary channel masks reach the actual native request");
                changed = explicit_desc;
                changed._multisample._sample_count = 2;
                changed._multisample._sample_mask = 1;
                changed._multisample._alpha_to_coverage = true;
                const auto device = static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice();
                for (const auto format : {initial_request->_description._render_target_formats[0], initial_request->_description._depth_stencil_format})
                {
                    D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS support{static_cast<DXGI_FORMAT>(format), 2};
                    Require(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &support, sizeof(support))) &&
                                support.NumQualityLevels > 0, "M11 production smoke requires 2x MSAA support for its HDR/depth fixture");
                }
                const auto samples = create_changed(changed);
                Require(samples->_native.SampleDesc.Count == 2 && samples->_native.SampleDesc.Quality == 0 &&
                            samples->_native.SampleMask == 1 && samples->_native.BlendState.AlphaToCoverageEnable,
                        "M11 explicit sample count/mask and alpha-to-coverage reach the actual native request");
                const auto reject_mismatch = [&](RHI::GraphicsPipelineDesc pipeline_desc)
                {
                    bool rejected = false;
                    try { (void)GraphicsPipelineStateObject::BuildRequest(pso_state, pipeline_desc); }
                    catch (const std::invalid_argument &) { rejected = true; }
                    Require(rejected, "M11 explicit descriptor cannot name a stale shader publication or mismatched binding layout");
                };
                changed = explicit_desc;
                ++changed._shaders[0]._revision;
                reject_mismatch(changed);
                changed = explicit_desc;
                changed._shaders[0]._fingerprint_low ^= 1u;
                reject_mismatch(changed);
                changed = explicit_desc;
                changed._layout = {};
                reject_mismatch(changed);
                std::cout << "M11 public pipeline requests PASS: legacy equivalence, four actual native pipelines, state/key coverage, shader/layout rejection\n";
            }
            auto initial_pso = GraphicsPipelineStateObject::Create(initial_request);
            Require(initial_pso->Hash() == initial_key, "PSO has its final key before native upload");
            GraphicsContext::Get().CreateResourceSync(initial_pso.get());
            Require(initial_pso->Hash() == initial_key, "Native upload cannot mutate PSO key");
            Require(GraphicsPipelineStateMgr::AddPSO(initial_pso) == initial_pso.get(), "First cache insertion");
            auto runtime_state = pso_state;
            runtime_state._rt_state._color_rt_num = 1;
            runtime_state._rt_state._color_rt[0] = EALGFormat::kALGFormatR16G16_FLOAT;
            const auto runtime_request = GraphicsPipelineStateObject::BuildRequest(runtime_state);
            Require(runtime_request != nullptr && runtime_request->_key != initial_key,
                    "Runtime lifecycle request has a distinct key");
            auto &runtime_manager = GraphicsPipelineStateMgr::Get();
            const auto native_creates_before = runtime_manager.GetRuntimeStats()._native_create_count;
            const auto pending_handle = runtime_manager.GetOrRequest(runtime_request, EPsoRequestPolicy::kMayDefer);
            Require(runtime_manager.GetStatus(pending_handle) == EPsoStatus::kPending,
                    "MayDefer request enters Pending before explicit completion");
            std::vector<Ref<GraphicsPipelineStateObject>> completed(32u);
            std::vector<std::jthread> producers;
            producers.reserve(completed.size());
            for (u32 index = 0; index < completed.size(); ++index)
            {
                producers.emplace_back([index, &completed, &runtime_manager, pending_handle]
                {
                    completed[index] = runtime_manager.EnsureReady(pending_handle);
                });
            }
            producers.clear();
            const auto runtime_ready = runtime_manager.TryAcquireReady(pending_handle);
            Require(runtime_ready != nullptr && runtime_manager.GetStatus(pending_handle) == EPsoStatus::kReady,
                    "Explicit completion publishes one Ready PSO");
            for (const auto &pso : completed)
                Require(pso == runtime_ready, "Same-key producers share one Ready object");
            Require(runtime_manager.GetRuntimeStats()._native_create_count == native_creates_before + 1u,
                    "Same-key GPU request invokes native creation once");
            const std::array<EALGFormat, 4> concurrent_formats = {
                EALGFormat::kALGFormatR8G8B8A8_UNORM, EALGFormat::kALGFormatR16G16_FLOAT,
                EALGFormat::kALGFormatR11G11B10_FLOAT, EALGFormat::kALGFormatR16G16B16A16_FLOAT};
            const std::array<ECullMode, 3> concurrent_culls = {
                ECullMode::kNone, ECullMode::kFront, ECullMode::kBack};
            std::vector<Ref<const GraphicsPsoRequest>> concurrent_requests;
            for (u32 index = 0; index < 12u; ++index)
            {
                auto state = runtime_state;
                state._rt_state._color_rt[0] = concurrent_formats[index % concurrent_formats.size()];
                state._raster_state._cull_mode = concurrent_culls[index / concurrent_formats.size()];
                auto request = GraphicsPipelineStateObject::BuildRequest(state);
                Require(request != nullptr, "Different-key request builds");
                for (const auto &previous : concurrent_requests)
                    Require(previous->_key != request->_key, "Different-key stress requests remain distinct");
                concurrent_requests.emplace_back(std::move(request));
            }
            const auto different_key_native_before = runtime_manager.GetRuntimeStats()._native_create_count;
            u32 expected_new_requests = 0u;
            for (const auto &request : concurrent_requests)
            {
                if (runtime_manager.TryAcquireReady(*request) == nullptr)
                    ++expected_new_requests;
            }
            std::vector<PsoHandle> concurrent_handles(concurrent_requests.size());
            std::vector<std::jthread> different_key_workers;
            for (u32 index = 0; index < concurrent_requests.size(); ++index)
            {
                different_key_workers.emplace_back([index, &concurrent_handles, &concurrent_requests, &runtime_manager]
                {
                    concurrent_handles[index] = runtime_manager.GetOrRequest(
                        concurrent_requests[index], EPsoRequestPolicy::kMustComplete);
                });
            }
            different_key_workers.clear();
            for (u32 index = 0; index < concurrent_handles.size(); ++index)
            {
                Require(runtime_manager.GetStatus(concurrent_handles[index]) == EPsoStatus::kReady,
                        "Different-key requests all become Ready");
                Require(runtime_manager.TryAcquireReady(concurrent_handles[index]) != nullptr,
                        "Different-key Ready entries are acquirable");
            }
            const auto different_key_native_after = runtime_manager.GetRuntimeStats()._native_create_count;
            const auto different_key_stats = runtime_manager.GetRuntimeStats();
            std::cout << "M2 different-key native creates="
                      << (different_key_native_after - different_key_native_before)
                      << " requested=" << concurrent_requests.size() << " new=" << expected_new_requests
                      << " max_concurrent_native_creates=" << different_key_stats._max_concurrent_native_create_count
                      << '\n';
            Require(different_key_native_after == different_key_native_before + expected_new_requests,
                    "Different-key requests each invoke native creation once");
            const auto root_source = output / "root_change.hlsl";
            auto root_text = Source("_Value", "_CameraValue");
            root_text.insert(root_text.find("float4 VS"),
                             "cbuffer CBufferPerCameraData:register(b3){float4 _CameraValue;};\n");
            Write(root_source, root_text);
            auto root_shader = Shader::Create(root_source.wstring());
            const auto root_snapshot = static_cast<D3DShader *>(root_shader.get())->CaptureGraphicsSnapshot(0, 0);
            Require(root_snapshot != nullptr &&
                        root_snapshot->_content._root_signature != first->_content._root_signature,
                    "Changed root bytes have a distinct content identity");
            Require(root_snapshot->_root_signature != first->_root_signature,
                    "Changed root bytes cannot alias native root");
            auto root_state = pso_state;
            root_state._p_vertex_shader = root_state._p_pixel_shader = root_shader.get();
            const auto root_request = GraphicsPipelineStateObject::BuildRequest(root_state);
            Require(root_request != nullptr && root_request->_key != initial_key, "Root change splits the native PSO key");
            auto root_pso = GraphicsPipelineStateObject::Create(root_request);
            GraphicsContext::Get().CreateResourceSync(root_pso.get());
            auto duplicate_state = pso_state;
            duplicate_state._p_vertex_shader = duplicate_state._p_pixel_shader = loaded.get();
            const auto duplicate_request = GraphicsPipelineStateObject::BuildRequest(duplicate_state);
            Require(duplicate_request->_key == initial_key && duplicate_request->_canonical_bytes ==
                    initial_request->_canonical_bytes, "Different Shader IDs share identical content identity");
            auto duplicate_pso = GraphicsPipelineStateObject::Create(duplicate_request);
            GraphicsContext::Get().CreateResourceSync(duplicate_pso.get());
            Require(GraphicsPipelineStateMgr::AddPSO(duplicate_pso) == initial_pso.get(),
                    "Duplicate insertion preserves the published pointer");
            GraphicsPsoRequest collision;
            collision._key = initial_key;
            collision._canonical_bytes = initial_request->_canonical_bytes;
            collision._canonical_bytes.push_back(0);
            bool collision_rejected = false;
            try { (void)GraphicsPipelineStateMgr::Get().FindReadyPSO(collision); }
            catch (const std::runtime_error &) { collision_rejected = true; }
            Require(collision_rejected, "Cache hit rejects a different full description with the same digest");
            auto dynamic_state = pso_state;
            dynamic_state._topology = ETopology::kTriangleStrip;
            dynamic_state._depth_stencil_state._stencil_ref_value = 37;
            Require(GraphicsPipelineStateObject::BuildRequest(dynamic_state)->_key == initial_key,
                    "IA triangle-strip and stencil reference do not split native identity");
            dynamic_state._topology = ETopology::kLine;
            Require(GraphicsPipelineStateObject::BuildRequest(dynamic_state)->_key != initial_key,
                    "Native topology type participates in the real request");
            CommandCustom native_check;
            native_check._func = [&](RHICommandBuffer *rhi)
            {
                auto &recording = rhi->RecordingContext();
                recording.ConfigureShader(shader.get(), 0, 0);
                recording.ConfigureBlendState(pso_state._blend_state.Hash());
                recording.ConfigureRasterizerState(pso_state._raster_state.Hash());
                recording.ConfigureDepthStencilState(pso_state._depth_stencil_state.Hash());
                recording.ConfigureTopology(ETopology::kTriangle);
                auto *native_cmd = static_cast<D3DCommandBuffer *>(rhi);
                auto *selected = recording.FindMatchPSO();
                Require(selected == initial_pso.get(), "Command lookup consumes the same canonical request");
                selected->Bind(rhi, BindParams{});
                Require(!native_cmd->SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST), "IA list was bound");
                recording.ConfigureTopology(ETopology::kTriangleStrip);
                Require(recording.FindMatchPSO() == selected, "Triangle strip shares the native PSO");
                selected->Bind(rhi, BindParams{});
                Require(!native_cmd->SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP), "IA strip was rebound");
                Require(recording.RenderingStatesData().PsoCacheHitCount == 2, "Actual ready lookups count as hits");
                auto stencil_state = pso_state;
                stencil_state._depth_stencil_state._b_front_stencil = true;
                const auto stencil_request = GraphicsPipelineStateObject::BuildRequest(stencil_state);
                auto stencil_pso = GraphicsPipelineStateObject::Create(stencil_request);
                GraphicsContext::Get().CreateResourceSync(stencil_pso.get());
                recording.ConfigureStencilReference(1);
                stencil_pso->Bind(rhi, BindParams{});
                Require(!native_cmd->SetStencilReference(1), "First stencil reference was bound");
                recording.ConfigureStencilReference(2);
                stencil_pso->Bind(rhi, BindParams{});
                Require(!native_cmd->SetStencilReference(2), "Same PSO binds changed stencil reference");
            };
            GraphicsContext::Get().SubmitGpuCommandSync(&native_check);
            GraphicsContext::Get().WaitForGpu();
            std::atomic<bool> invalid = false;
            std::atomic<u64> reads = 0;
            std::jthread reader([&](std::stop_token stop)
            {
                while (!stop.stop_requested())
                {
                    const auto snapshot = native_shader->CaptureGraphicsSnapshot(0, 0);
                    if (snapshot == nullptr || snapshot->_vertex_shader == nullptr) { invalid = true; break; }
                    auto *blob = snapshot->_vertex_shader.Get();
                    if (HashPsoBytes({static_cast<const u8 *>(blob->GetBufferPointer()), blob->GetBufferSize()}) !=
                        snapshot->_content._vertex_shader) { invalid = true; break; }
                    for (const auto &[name, binding] : snapshot->_bindings)
                    {
                        if ((binding._res_type & EBindResDescType::kCBufferAttribute) &&
                            binding._p_root_cbuf != nullptr)
                        {
                            const auto root = snapshot->_bindings.find(binding._p_root_cbuf->_name);
                            if (root == snapshot->_bindings.end() || &root->second != binding._p_root_cbuf)
                                invalid = true;
                        }
                    }
                    ++reads;
                }
            });
            Write(source, Source("_OtherValue", "0.5"));
            Require(shader->PreProcessShader(), "Reprocess source metadata");
            Require(shader->Compile(0, 0, EShaderCompilePolicy::kForceCompile), "Reload compiles successfully");
            const auto reloaded = native_shader->CaptureGraphicsSnapshot(0, 0);
            const auto reloaded_request = GraphicsPipelineStateObject::BuildRequest(pso_state);
            Require(reloaded_request->_key != initial_key, "Same logical Shader reload obtains a new native key");
            Require(GraphicsPipelineStateMgr::Get().FindReadyPSO(*initial_request) == initial_pso.get(),
                    "Old immutable version remains available to existing recordings");
            const auto old_handle = runtime_manager.GetOrRequest(initial_request, EPsoRequestPolicy::kMayDefer);
            const auto old_ready = runtime_manager.TryAcquireReady(old_handle);
            const auto reloaded_handle = runtime_manager.GetOrRequest(reloaded_request, EPsoRequestPolicy::kMustComplete);
            const auto reloaded_ready = runtime_manager.TryAcquireReady(reloaded_handle);
            Require(old_ready == initial_pso && reloaded_ready != nullptr && reloaded_ready != old_ready,
                    "Hot reload publishes a new Ready generation without replacing the old lease");
            Require(runtime_manager.GetStatus(old_handle) == EPsoStatus::kReady &&
                        runtime_manager.GetStatus(reloaded_handle) == EPsoStatus::kReady,
                    "Old and new hot-reload generations remain observable as Ready");
            Require(reloaded->_revision > first->_revision, "Successful reload advances revision");
            Require(reloaded->_content._pixel_shader != first->_content._pixel_shader, "Reload changes DXIL content");
            Require(reloaded->_content._binding_layout != first->_content._binding_layout,
                    "Reload changes binding ABI");
            Require(first->_bindings.contains("_Value") && !first->_bindings.contains("_OtherValue"),
                    "Old snapshot metadata remains unchanged");
            Write(source, "invalid Shader syntax\n");
            (void)shader->Compile(0, 0, EShaderCompilePolicy::kForceCompile);
            Require(native_shader->CaptureGraphicsSnapshot(0, 0) == reloaded,
                    "Failed reload retains published snapshot");
            Require(shader->GetVariantState(0, 0) == EShaderVariantState::kReady,
                    "Failed reload retains Ready fallback");
            reader.request_stop();
            reader.join();
            Require(!invalid && reads > 0, "Concurrent readers see complete owned revisions");
            const auto reordered_source = output / "reordered.hlsl";
            const String first_pass = "//pass begin::\n//name: First\n//vert: VS\n//pixel: PS\n//pass end::\n";
            const String second_pass = "//pass begin::\n//name: Second\n//vert: VS\n//pixel: PS\n//pass end::\n";
            const String shader_source = Source("_Value", "0.25");
            const String body = shader_source.substr(shader_source.find("cbuffer"));
            Write(reordered_source, "//info begin\n" + first_pass + second_pass + "//info end\n" + body);
            auto reordered_shader = Shader::Create(reordered_source.wstring());
            auto *reordered_native = static_cast<D3DShader *>(reordered_shader.get());
            const auto old_first = reordered_native->CaptureGraphicsSnapshot(0, 0);
            const auto old_second = reordered_native->CaptureGraphicsSnapshot(1, 0);
            Require(old_first != nullptr && old_second != nullptr, "Two-pass source publishes both revisions");
            Write(reordered_source, "//info begin\n" + second_pass + first_pass + "//info end\n" + body);
            Require(reordered_shader->PreProcessShader(), "Reordered pass metadata parses");
            Require(reordered_native->CaptureGraphicsSnapshot(0, 0) == old_second &&
                    reordered_native->CaptureGraphicsSnapshot(1, 0) == old_first, "Snapshots follow pass names");
            Require(reordered_shader->Compile(EShaderCompilePolicy::kForceCompile), "Reordered passes recompile");
            GraphicsPipelineStateMgr::Get().ProcessPendingShaderCompiles();
            GraphicsContext::Get().WaitForGpu();
            Require(s_info_queue != nullptr && !ReportNativeErrors(),
                    "No DX12 errors during native snapshot consumption");
            std::cout << "Shader snapshot GPU checks PASS; concurrent reads=" << reads << std::endl;
        }
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        app.Finalize();
    }
    catch (...)
    {
        app.Finalize();
        throw;
    }
}

int wmain(int argc, wchar_t **argv)
{
    try
    {
        TestCpuObjectShaderIdentity();
        TestContentIdentity();
        TestRegistrySnapshots();
        TestShaderNameRegistrySharedState();
    if (argc == 3 || argc == 4) TestSnapshots(argv[1], argv[2], argc == 4 ? argv[3] : nullptr);
    else Require(argc == 1, "Usage: ShaderPsoIdentitySmoke [project.ailuproject output_directory [engine_res_root]]");
        std::cout << "ShaderPsoIdentitySmoke PASS\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "ShaderPsoIdentitySmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
