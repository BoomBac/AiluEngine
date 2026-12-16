#include <chrono>
#include <fstream>
#include <algorithm>
#include "Render/ShaderBindingLayout.h"
#include "Render/ShaderNameRegistry.h"
#pragma once

#include "FrameResourceValidation.h"
#include "RhiFramePoolValidation.h"
#include "RhiTextureIntegrationValidation.h"
#include "RhiBindingNativeSchemaValidation.h"
#include "RhiBindingLargeConstantsValidation.h"
#include "RhiBindingRasterValidation.h"
#include "RhiBindingStructConstantsValidation.h"
#include "RHI/DX12/D3DShaderReflectionUtils.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/DescriptorManager.h"
#include "RHI/Types/Binding.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/FrameAllocator.h"
#include "Render/ShaderArtifactCache.h"
#include <array>
#include <cstring>
#include <future>

namespace Ailu::Tests
{
    inline void RunBindingIntegrationValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        namespace dx = RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<dx::D3DContext &>(context);
        auto *device = native_context.GetDevice();
        auto *descriptor_allocator = native_context.ValidationDescriptorAllocator();
        std::ofstream observations(directory / "binding-integration.csv");
        observations << "case,check,result\n";
        u32 checks = 0, gpu_cases = 0;
        std::ofstream reflected_bindings(directory / "binding-reflection.csv");
        reflected_bindings << "phase,shader_path,stage_flags,type,count,register,space,root_slot,kind,push_offset,push_size\n";
        const auto write_layout = [&](const char *phase, const std::filesystem::path &source, const ShaderBindingLayout &layout)
        {
            for (const auto &binding : layout.ResourceLayout()._bindings)
            {
                i32 root_slot = -1;
                const char *kind = "static-sampler";
                for (const auto &mapping : layout.NativeBindings())
                    if (mapping._binding == binding)
                    {
                        root_slot = static_cast<i32>(mapping._root_slot);
                        kind = mapping._kind == EShaderNativeBindingKind::kRootConstantBuffer ? "root-cbv" : "descriptor-table";
                        break;
                    }
                reflected_bindings << phase << ",\"" << source.generic_string() << "\"," << static_cast<u32>(binding._stages) << ','
                    << static_cast<u32>(binding._type) << ',' << binding._count << ',' << binding._binding << ',' << binding._set << ','
                    << root_slot << ',' << kind << ",0,0\n" << std::flush;
            }
            for (const auto &range : layout.ResourceLayout()._push_constants)
                reflected_bindings << phase << ",\"" << source.generic_string() << "\"," << static_cast<u32>(range._stages)
                    << ",push-constant,1," << range._binding << ',' << range._set << ",-1,push-constant," << range._offset << ','
                    << range._size << '\n' << std::flush;
        };
        const auto check = [&](bool valid, const char *name)
        {
            observations << name << ',' << ++checks << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(valid, name);
        };
        const auto rejects = [&](auto &&operation, const char *name)
        {
            bool rejected = false;
            try { operation(); } catch (const std::exception &) { rejected = true; }
            check(rejected, name);
        };
        ValidateBindingNativeSchema(check, rejects);
        D3D12_SHADER_INPUT_BIND_DESC reflected{};
        reflected.Name = "g_bindless_texture2d";
        reflected.Type = D3D_SIT_TEXTURE;
        reflected.Dimension = D3D_SRV_DIMENSION_TEXTURE2D;
        reflected.Space = 8;
        for (const auto count : {0u, UINT_MAX, dx::GPUVisibleDescriptorAllocator::kBindlessSRVCapacity})
        {
            reflected.BindCount = count;
            const auto parsed = dx::ShaderReflectionUtils::ParseBindResource(reflected);
            check(parsed.second._descriptor_count == dx::GPUVisibleDescriptorAllocator::kBindlessSRVCapacity,
                  "BIND-01 native reflection normalizes explicit and unbounded bindless capacity");
        }
        reflected.BindCount = dx::GPUVisibleDescriptorAllocator::kBindlessSRVCapacity - 1;
        rejects([&] { (void)dx::ShaderReflectionUtils::ParseBindResource(reflected); }, "BIND-02 bindless declared array capacity mismatch rejects");
        reflected.Name = "_OrdinaryArray";
        reflected.BindCount = 2;
        rejects([&] { (void)dx::ShaderReflectionUtils::ParseBindResource(reflected); },
                "BIND-02 unsupported ordinary reflected array rejects before native root creation");
        reflected.BindCount = 1;
        reflected.Name = "_TextureOne";
        reflected.Space = 0;
        const auto first_binding = dx::ShaderReflectionUtils::ParseBindResource(reflected);
        reflected.Name = "_TextureTwo";
        const auto second_binding = dx::ShaderReflectionUtils::ParseBindResource(reflected);
        ShaderReflectionResourceMap conflict;
        conflict.insert(first_binding);
        conflict.insert(second_binding);
        rejects([&] { dx::ShaderReflectionUtils::ValidateRootBindings(conflict); }, "BIND-02 actual reflection adapter rejects overlapping texture registers");
        reflected.Name = "_FixedSampler";
        reflected.Type = D3D_SIT_SAMPLER;
        reflected.Dimension = D3D_SRV_DIMENSION_UNKNOWN;
        reflected.uFlags = D3D_SIF_COMPARISON_SAMPLER;
        rejects([&] { (void)dx::ShaderReflectionUtils::ParseBindResource(reflected); }, "BIND-02 fixed ordinary sampler rejects comparison declaration");
        reflected.BindPoint = 6;
        reflected.uFlags = 0;
        rejects([&] { (void)dx::ShaderReflectionUtils::ParseBindResource(reflected); }, "BIND-02 fixed shadow sampler requires comparison declaration");
        reflected.uFlags = D3D_SIF_COMPARISON_SAMPLER;
        check(dx::ShaderReflectionUtils::ParseBindResource(reflected).second._res_slot == 6, "BIND-01 fixed shadow sampler comparison ABI accepted");
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        const std::array<float, 3> colors{.25f, .5f, .75f};
        std::array<Ref<RenderTexture>, 3> textures;
        for (unsigned index = 0; index < textures.size(); ++index)
        {
            textures[index] = RenderTexture::Create(4, 4, "M10 binding source", ERenderTargetFormat::kRGBAFloat, false, true, true);
            context.CreateResourceSync(textures[index].get());
            auto clear = CommandBufferPool::Get("M10 initialize source");
            clear->SetRenderTarget(textures[index].get());
            clear->ClearRenderTarget(Color(colors[index], colors[index], colors[index], 1));
            context.ExecuteCommandBufferSync(clear);
            CommandBufferPool::Release(clear);
        }
        context.WaitForGpu();

        const auto compute_path = directory / "BindingCompute.hlsl";
        std::ofstream(compute_path) << R"(#pragma kernel Main
Texture2D<float4> _M10Input : register(t0);
StructuredBuffer<float4> _M10Buffer : register(t1);
RWStructuredBuffer<float4> _M10Output : register(u0);
SamplerState g_material_samplers[2048] : register(s0, space11);
cbuffer ComputeCB : register(b0)
{
    uint _M10Index;
    uint _M10Sampler;
    float _M10Bias;
};
[numthreads(1,1,1)] void Main(uint3 id : SV_DispatchThreadID) {
    _M10Output[_M10Index] = _M10Input.SampleLevel(g_material_samplers[_M10Sampler], float2(.5,.5), 0) + _M10Buffer[0] + _M10Bias;
}
)";
        BufferDesc input_desc;
        input_desc._size = 256;
        input_desc._element_size = 16;
        input_desc._element_num = 16;
        input_desc._target = EGPUBufferTarget::kStructured;
        auto input = GPUBuffer::CreateSync(input_desc, "M10 buffer input");
        std::array<float, 64> input_data;
        input_data.fill(.03125f);
        input->SetData(reinterpret_cast<const u8 *>(input_data.data()), sizeof(input_data));
        auto output = GPUBuffer::CreateSync(input_desc, "M10 binding output");
        auto compute = ComputeShader::Create(compute_path.wstring());
        check(compute && compute->Compile(EShaderCompilePolicy::kForceCompile), "BIND-01 production compute reflection compiles mixed CBV SRV UAV sampler");
        const auto kernel = compute->FindKernel("Main");
        check(compute->IsKernelValid(kernel), "BIND-01 compiled kernel is published");
        const auto sampler = context.GetOrCreateSampler(RHI::SamplerDesc{});
        check(sampler.IsValid(), "BIND-03 native sampler cache publishes typed handle");
        const auto sampler_index = context.GetSamplerIndex(sampler);
        compute->SetInt("_M10Sampler", sampler_index);
        compute->SetFloat("_M10Bias", .125f);
        compute->SetBuffer("_M10Buffer", input.get());
        compute->SetBuffer("_M10Output", output.get());
        std::ofstream constant_layout(directory / "binding-constant-layout.csv");
        constant_layout << "name,type,offset,size\n";
        const auto *initial_compute_layout = compute->GetBindingLayout(kernel, compute->ActiveVariant(kernel));
        write_layout("compiled-compute", compute_path, *initial_compute_layout);
        for (const auto *name : {"_M10Index", "_M10Sampler", "_M10Bias"})
        {
            const auto *binding = initial_compute_layout->Find(ShaderPropertyRegistry::Get().Intern(name));
            if (binding) constant_layout << name << ',' << static_cast<u32>(binding->_resource_type) << ','
                                         << binding->_buffer_offset << ',' << binding->_buffer_size << '\n' << std::flush;
        }
        const auto property = ShaderPropertyRegistry::Get().Intern("_M10Input");
        ComputeShader::SetGlobalTexture("_M10Input", textures[0].get());
        std::ofstream constant_bytes(directory / "binding-constant-snapshots.csv");
        constant_bytes << "phase,index_word,sampler_word,bias_word\n";
        const auto write_snapshot = [&](const char *phase, const ComputeDispatchSnapshot &snapshot)
        {
            std::array<u32, 3> words{};
            std::memcpy(words.data(), snapshot._cbuf_data.data(), sizeof(words));
            constant_bytes << phase << ',' << words[0] << ',' << words[1] << ',' << words[2] << '\n' << std::flush;
        };
        ComputeDispatchSnapshot first_snapshot;
        compute->CaptureDispatchState(kernel, first_snapshot);
        write_snapshot("first", first_snapshot);
        check(first_snapshot._is_ready, "BIND-04 mixed-resource dispatch snapshot is ready");
        const auto contains = [](const ComputeDispatchSnapshot &snapshot, GpuResourceHandle handle, u16 priority)
        {
            for (unsigned index = 0; index < snapshot._entry_count; ++index)
                if (snapshot._entries[index]._resource == handle && snapshot._entries[index]._priority == priority) return true;
            return false;
        };
        check(contains(first_snapshot, textures[0]->Handle(), PipelineResource::kPriorityGlobal), "BIND-05 global resource supplies absent local binding");
        HashMap<ShaderPropertyId, CommandResourceBinding> overrides;
        overrides[property] = {textures[1].get(), EBindResDescType::kTexture2D, {}};
        ComputeDispatchSnapshot command_snapshot;
        compute->CaptureDispatchState(kernel, command_snapshot, &overrides);
        write_snapshot("command", command_snapshot);
        check(contains(command_snapshot, textures[1]->Handle(), PipelineResource::kPriorityCmd), "BIND-05 command resource overrides global binding");
        // Record all three priority cases before submitting; subsequent setters must not mutate already captured packets.
        auto dispatch = CommandBufferPool::Get("M10 production binding priorities");
        compute->SetInt("_M10Index", 0);
        dispatch->Dispatch(compute.get(), kernel, 1, 1, 1);
        dispatch->SetGlobalTexture("_M10Input", textures[1].get());
        compute->SetInt("_M10Index", 1);
        dispatch->Dispatch(compute.get(), kernel, 1, 1, 1);
        compute->SetTexture("_M10Input", textures[2].get());
        ComputeDispatchSnapshot local_snapshot;
        compute->CaptureDispatchState(kernel, local_snapshot, &overrides);
        write_snapshot("local", local_snapshot);
        check(contains(local_snapshot, textures[2]->Handle(), PipelineResource::kPriorityLocal),
              "BIND-05 local resource preserves priority above command override");
        check(contains(first_snapshot, textures[0]->Handle(), PipelineResource::kPriorityGlobal), "BIND-05 later setters preserve earlier dispatch snapshot");
        compute->SetInt("_M10Index", 2);
        dispatch->Dispatch(compute.get(), kernel, 1, 1, 1);
        context.ExecuteCommandBufferSync(dispatch);
        CommandBufferPool::Release(dispatch);
        context.WaitForGpu();
        std::array<float, 64> actual{};
        context.ReadBack(output.get(), reinterpret_cast<u8 *>(actual.data()), sizeof(actual));
        std::ofstream samples(directory / "binding-gpu-samples.csv");
        samples << "phase,sample,channel,actual,expected\n";
        for (unsigned sample = 0; sample < 3; ++sample)
            for (unsigned channel = 0; channel < 4; ++channel)
                samples << "legacy-priorities," << sample << ',' << channel << ',' << actual[sample * 4 + channel] << ','
                        << (channel == 3 ? 1.f : colors[sample]) + .03125f + .125f << '\n' << std::flush;
        for (unsigned sample = 0; sample < 3; ++sample)
            for (unsigned channel = 0; channel < 4; ++channel)
                check(actual[sample * 4 + channel] == (channel == 3 ? 1.f : colors[sample]) + .03125f + .125f,
                      "BIND-03/04/05 independent GPU texture sampler CBV SRV UAV priority oracle");
        ++gpu_cases;
        ComputeShader::SetGlobalTexture("_M10Input", nullptr);

        const auto *compute_layout = compute->GetBindingLayout(kernel, compute->ActiveVariant(kernel));
        check(compute_layout && !RHI::ValidateBindingLayout(compute_layout->ResourceLayout()), "BIND-01 compiled compute publishes portable binding layout");
        auto uniform = GPUBuffer::CreateSync(RHI::BufferDesc{256, RHI::EBufferUsage::kUniform, RHI::EMemoryUsage::kCpuUpload}, "M10 typed CBV");
        struct Constants { u32 _index, _sampler; float _bias; };
        const Constants typed_constants{4, sampler_index, .0625f};
        void *mapped_constants = nullptr;
        const D3D12_RANGE no_read{};
        check(SUCCEEDED(uniform->NativeResource().As<ID3D12Resource>()->Map(0, &no_read, &mapped_constants)),
              "BIND-04 typed uniform maps exact native allocation");
        std::memset(mapped_constants, 0, 256);
        std::memcpy(mapped_constants, &typed_constants, sizeof(typed_constants));
        uniform->NativeResource().As<ID3D12Resource>()->Unmap(0, nullptr);
        const auto uniform_view = uniform->GetOrCreateBufferView(
            RHI::DefaultBufferViewDesc(uniform->GetResourceDesc(), RHI::EBufferViewType::kConstant));
        auto buffer_view_desc = RHI::DefaultBufferViewDesc(input->GetResourceDesc(), RHI::EBufferViewType::kShaderResource, RHI::EBufferViewMode::kStructured);
        buffer_view_desc._stride = 16;
        const auto input_view = input->GetOrCreateBufferView(buffer_view_desc);
        buffer_view_desc._type = RHI::EBufferViewType::kStorage;
        const auto output_view = output->GetOrCreateBufferView(buffer_view_desc);
        const auto typed_texture = textures[1]->GetOrCreateTextureView(RHI::DefaultTextureViewDesc(textures[1]->GetPhysicalTextureDesc()));
        RHI::BindingSetDesc typed_set;
        for (const auto &binding : compute_layout->ResourceLayout()._bindings)
        {
            if (RHI::HasBindingFlag(binding._flags, RHI::EBindingFlags::kStaticSampler)) continue;
            RHI::BindingValue value;
            value._set = binding._set; value._binding = binding._binding; value._type = binding._type;
            if (binding._type == RHI::EBindingType::kSampler) value._sampler = sampler;
            else if (binding._type == RHI::EBindingType::kConstantBuffer) value._view = uniform_view;
            else if (binding._type == RHI::EBindingType::kSampledTexture) value._view = typed_texture;
            else if (binding._type == RHI::EBindingType::kReadOnlyBuffer) value._view = input_view;
            else if (binding._type == RHI::EBindingType::kStorageBuffer) value._view = output_view;
            typed_set._bindings.push_back(value);
        }
        check(!RHI::ValidateBindingSet(compute_layout->ResourceLayout(), typed_set), "BIND-01 typed set structurally matches actual compute reflection");
        auto typed_command = CommandBufferPool::Get("M10 typed compute binding");
        ComputeDispatchSnapshot typed_snapshot;
        compute->CaptureDispatchState(kernel, typed_snapshot);
        // Use the normal worker publication boundary before replaying the newly acquired constant-buffer snapshot.
        typed_command->RecordNativeCallback([&](RHICommandBuffer *recording)
        {
            auto *native_typed = static_cast<dx::D3DCommandBuffer *>(recording);
            compute->Bind(native_typed, kernel, typed_snapshot);
            auto bad_set = typed_set;
            bad_set._bindings.pop_back();
            rejects([&] { native_typed->BindBindingSet(*compute_layout, bad_set, true); }, "BIND-02 actual native typed set rejects missing binding");
            for (unsigned failure = 0; failure < 5; ++failure)
            {
                bad_set = typed_set;
                auto &bad = *std::find_if(bad_set._bindings.begin(), bad_set._bindings.end(), [](const auto &value)
                    { return value._type == RHI::EBindingType::kSampledTexture; });
                if (failure == 0) bad._view = {};
                if (failure == 1) ++bad._view._resource_generation;
                if (failure == 2) ++bad._view._resource_version;
                if (failure == 3) bad._view = output_view;
                if (failure == 4) bad._array_element = 1;
                rejects([&] { native_typed->BindBindingSet(*compute_layout, bad_set, true); },
                        "BIND-02 native missing stale foreign-version wrong-kind and array-overflow rejects");
            }
            native_typed->BindBindingSet(*compute_layout, typed_set, true);
            native_typed->NativeCmdList()->Dispatch(1, 1, 1);
        });
        context.ExecuteCommandBufferSync(typed_command);
        CommandBufferPool::Release(typed_command);
        context.WaitForGpu();
        context.ReadBack(output.get(), reinterpret_cast<u8 *>(actual.data()), sizeof(actual));
        for (unsigned channel = 0; channel < 4; ++channel)
            samples << "typed-compute,4," << channel << ',' << actual[16 + channel] << ','
                    << (channel == 3 ? 1.f : .5f) + .03125f + .0625f << '\n' << std::flush;
        for (unsigned channel = 0; channel < 4; ++channel)
            check(actual[16 + channel] == (channel == 3 ? 1.f : .5f) + .03125f + .0625f,
                  "BIND-03/04 actual typed view sampler and root CBV replace legacy bindings with independent GPU output");
        ++gpu_cases;

        const auto graphics_path = directory / "BindingGraphics.hlsl";
        std::ofstream(graphics_path) << R"(//info begin
//pass begin::
//name: M10Binding
//vert: FullscreenVSMain
//pixel: PSMain
//Cull: Back
//ZTest: Always
//ZWrite: Off
//pass end::
//info end
#include "Engine/Res/Shaders/hlsl/fullscreen_quad.hlsli"
Texture2D<float4> _M10Input : register(t0);
SamplerState g_material_samplers[2048] : register(s0, space11);
float4 PSMain(FullScreenPSInput input) : SV_TARGET { return _M10Input.SampleLevel(g_material_samplers[0], input.uv, 0); }
)";
        auto graphics = Shader::Create(graphics_path.wstring());
        check(graphics && graphics->Compile(EShaderCompilePolicy::kForceCompile), "BIND-01 production graphics reflection compiles");
        auto material = MakeRef<Material>(graphics.get(), "M10 binding material");
        const auto *layout = graphics->GetBindingLayout(0, 0);
        write_layout("compiled-graphics", graphics_path, *layout);
        check(layout && !RHI::ValidateBindingLayout(layout->ResourceLayout()), "BIND-01 published graphics layout is valid portable schema");
        check(layout && !RHI::ValidateBindingLayout(layout->ResourceLayout(), BuildResourceBindingLayout(graphics->GetBindResInfo(0, 0))),
              "BIND-01 compiled reflection and published layout agree");
        auto &artifact_cache = ShaderArtifactCache::Get();
        artifact_cache.Clear();
        const auto disk_bytes = artifact_cache.Stats()._artifact_bytes_read.load();
        const auto compiled_variants = artifact_cache.Stats()._compiled_variant_count.load();
        const auto graphics_hits = artifact_cache.Stats()._graphics_hit_count.load(), compute_hits = artifact_cache.Stats()._compute_hit_count.load();
        auto hydrated_graphics = Shader::Create(graphics_path.wstring());
        auto hydrated_compute = ComputeShader::Create(compute_path.wstring());
        const auto *hydrated_graphics_layout = hydrated_graphics->GetBindingLayout(0, 0);
        const auto hydrated_kernel = hydrated_compute->FindKernel("Main");
        const auto *hydrated_compute_layout = hydrated_compute->GetBindingLayout(hydrated_kernel, hydrated_compute->ActiveVariant(hydrated_kernel));
        write_layout("hydrated-graphics", graphics_path, *hydrated_graphics_layout);
        write_layout("hydrated-compute", compute_path, *hydrated_compute_layout);
        check(artifact_cache.Stats()._graphics_hit_count > graphics_hits && artifact_cache.Stats()._compute_hit_count > compute_hits &&
              artifact_cache.Stats()._artifact_bytes_read > disk_bytes && artifact_cache.Stats()._compiled_variant_count == compiled_variants,
              "BIND-01 compute and graphics hydrate serialized disk artifacts without recompilation");
        check(hydrated_graphics_layout && RHI::CanonicalBindingLayoutEqual(layout->ResourceLayout(), hydrated_graphics_layout->ResourceLayout()),
              "BIND-01 serialized graphics descriptor count stage and register schema survive hydration");
        check(hydrated_compute_layout && RHI::CanonicalBindingLayoutEqual(compute_layout->ResourceLayout(), hydrated_compute_layout->ResourceLayout()),
              "BIND-01 serialized compute descriptor count stage and register schema survive hydration");
        const auto same_mapping = [](const ShaderBindingLayout &left, const ShaderBindingLayout &right)
        {
            if (left.NativeBindings().size() != right.NativeBindings().size()) return false;
            for (const auto &binding : left.NativeBindings())
            {
                bool found = false;
                for (const auto &other : right.NativeBindings())
                    found |= binding._binding == other._binding && binding._root_slot == other._root_slot && binding._kind == other._kind;
                if (!found) return false;
            }
            return true;
        };
        check(same_mapping(*layout, *hydrated_graphics_layout) && same_mapping(*compute_layout, *hydrated_compute_layout),
              "BIND-01 serialized layouts hydrate the same native root parameter mapping");
        Shader::SetGlobalTexture("_M10Input", textures[0].get());
        auto &allocator = *FrameResourceManager::Get().GetActiveFrameAllocator();
        const auto global = Shader::CaptureGlobalResourceSnapshot();
        const auto global_draw = material->CaptureDrawState(0, FrameResourceManager::Get().GetActiveFrameSlot(), context.GetFrameCount(), allocator, global);
        const auto draw_contains = [](const MaterialDrawState &draw, GpuResourceHandle handle, u16 priority)
        {
            for (unsigned index = 0; index < draw._bindings._entry_count; ++index)
                if (draw._bindings._entries[index]._resource == handle && draw._bindings._entries[index]._priority == priority) return true;
            return false;
        };
        check(draw_contains(global_draw, textures[0]->Handle(), PipelineResource::kPriorityGlobal), "BIND-05 material snapshot resolves global binding");
        Vector<Material::ResolvedCommandBinding> draw_overrides;
        Material::ResolvedCommandBinding resolved;
        resolved._property_id = property;
        resolved._binding = overrides[property];
        resolved._bind_slot = layout->Find(property)->_bind_slot;
        resolved._layout_type = static_cast<i32>(layout->Find(property)->_resource_type);
        resolved._is_ok = true;
        draw_overrides.push_back(resolved);
        const auto command_draw = material->CaptureDrawState(0, FrameResourceManager::Get().GetActiveFrameSlot(),
            context.GetFrameCount(), allocator, global, &draw_overrides);
        check(draw_contains(command_draw, textures[1]->Handle(), PipelineResource::kPriorityCmd), "BIND-05 graphics command overrides global binding");
        material->SetTexture("_M10Input", textures[2].get());
        const auto local_draw = material->CaptureDrawState(0, FrameResourceManager::Get().GetActiveFrameSlot(),
            context.GetFrameCount(), allocator, global, &draw_overrides);
        check(draw_contains(local_draw, textures[2]->Handle(), PipelineResource::kPriorityLocal),
              "BIND-05 graphics local binding preserves established highest priority");
        check(draw_contains(global_draw, textures[0]->Handle(), PipelineResource::kPriorityGlobal),
              "BIND-05 graphics snapshot stays immutable after material setter");
        Shader::SetGlobalTexture("_M10Input", nullptr);
        // Startup enqueues built-in mesh uploads. This isolated fixture enters native rendering before the normal application frame drain.
        const auto fullscreen = Mesh::s_fullscreen_triangle.lock();
        check(fullscreen && fullscreen->GetIndexBuffer(), "BIND-07 built-in fullscreen mesh and index owner are present");
        const auto index_buffer = fullscreen->GetIndexBuffer();
        const auto vertex_buffer = fullscreen->GetVertexBuffer();
        const bool index_ready_before = index_buffer->IsReady(), vertex_ready_before = !vertex_buffer || vertex_buffer->IsReady();
        if (!index_buffer->IsReady() || !index_buffer->NativeResource()._res) context.CreateResourceSync(index_buffer.get());
        if (vertex_buffer && !vertex_buffer->IsReady()) context.CreateResourceSync(vertex_buffer.get());
        context.WaitForGpu();
        check(index_buffer->IsReady() && index_buffer->NativeResource()._res && index_buffer->GetCount() == 3,
              "BIND-07 fullscreen index buffer is uploaded and ready before indexed draw");
        check(!vertex_buffer || (vertex_buffer->IsReady() && vertex_buffer->GetVertexCount() == 3),
              "BIND-07 fullscreen SV_VERTEXID needs no vertex buffer and any optional wrapper is ready");
        std::array<u32, 3> actual_indices{};
        native_context.ReadBack(static_cast<dx::D3DIndexBuffer *>(index_buffer.get())->Resource(),
            reinterpret_cast<u8 *>(actual_indices.data()), sizeof(actual_indices));
        check(actual_indices == std::array<u32, 3>{0, 1, 2}, "BIND-07 independent GPU readback confirms actual fullscreen indices zero one two");
        std::ofstream(directory / "binding-fullscreen-input.json") << "{\"index_ready_before\":" << (index_ready_before ? "true" : "false")
            << ",\"vertex_ready_before\":" << (vertex_ready_before ? "true" : "false")
            << ",\"vertex_buffer_present\":" << (vertex_buffer ? "true" : "false")
            << ",\"index_ready\":true,\"vertex_ready\":true,\"gpu_indices\":["
            << actual_indices[0] << ',' << actual_indices[1] << ',' << actual_indices[2] << "]}\n";
        auto target = RenderTexture::Create(4, 4, "M10 binding raster output", ERenderTargetFormat::kRGBAFloat, false, true, true);
        context.CreateResourceSync(target.get());
        auto warmup = CommandBufferPool::Get("M10 raster warmup");
        warmup->SetRenderTarget(target.get());
        warmup->DrawFullScreenQuad(material.get());
        context.ExecuteCommandBufferSync(warmup);
        CommandBufferPool::Release(warmup);
        context.WaitForGpu();
        (void)ReadBindingRaster(target.get(), {.75f, .75f, .75f, 1.f}, directory / "binding-raster-warmup.csv");
        descriptor_allocator->EnableValidationStatistics(true);
        const auto started = std::chrono::steady_clock::now();
        auto repeated = CommandBufferPool::Get("M10 1024 draw binding cache");
        repeated->SetRenderTarget(target.get());
        for (unsigned draw = 0; draw < 1024; ++draw) repeated->DrawFullScreenQuad(material.get());
        // Switch from graphics to compute and back in the same native command stream.
        compute->SetInt("_M10Index", 3);
        repeated->Dispatch(compute.get(), kernel, 1, 1, 1);
        repeated->SetRenderTarget(target.get());
        repeated->DrawFullScreenQuad(material.get());
        u64 actual_draws = 0, actual_draw_commands = 0, actual_dispatches = 0;
        repeated->RecordNativeCallback([&](RHICommandBuffer *command)
        {
            const auto &statistics = static_cast<dx::D3DCommandBuffer *>(command)->Statistics();
            actual_draws = statistics._draw_call;
            actual_draw_commands = statistics._draw_command_count;
            actual_dispatches = statistics._dispatch_call;
            std::ofstream(directory / "binding-native-counts.json") << "{\"draws\":" << actual_draws
                << ",\"draw_commands\":" << actual_draw_commands << ",\"dispatches\":" << actual_dispatches << "}\n";
        });
        const auto record_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        context.ExecuteCommandBufferSync(repeated);
        CommandBufferPool::Release(repeated);
        context.WaitForGpu();
        const auto statistics = descriptor_allocator->ReadValidationStatistics();
        check(statistics._descriptor_copies <= 8 && statistics._ring_allocations <= 8 && statistics._ring_overflow == 0,
              "BIND-10 1025 actual draws reuse descriptors without per-draw heap allocation");
        check(actual_draws == 1025 && actual_draw_commands == 1025 && actual_dispatches == 1,
              "BIND-10 native recorder confirms all 1025 draws and one dispatch actually execute");
        check(ReadBindingRaster(target.get(), {.75f, .75f, .75f, 1.f}, directory / "binding-raster-repeated.csv"),
              "BIND-07 1025 graphics draws retain exact texture through compute root switching");
        ++gpu_cases;
        context.ReadBack(output.get(), reinterpret_cast<u8 *>(actual.data()), sizeof(actual));
        for (unsigned channel = 0; channel < 4; ++channel)
            samples << "root-switch,3," << channel << ',' << actual[12 + channel] << ','
                    << (channel == 3 ? 1.f : .75f) + .03125f + .125f << '\n' << std::flush;
        for (unsigned channel = 0; channel < 4; ++channel)
            check(actual[12 + channel] == (channel == 3 ? 1.f : .75f) + .03125f + .125f,
                  "BIND-07 graphics compute graphics switching retains correct compute root bindings");
        ++gpu_cases;
        std::ofstream(directory / "binding-allocation.json") << "{\"draws\":1025,\"dispatches\":1,\"frontend_record_ms\":" << record_ms
            << ",\"descriptor_copies\":" << statistics._descriptor_copies << ",\"ring_allocations\":" << statistics._ring_allocations
            << ",\"cache_hits\":" << statistics._cache_hits << ",\"ring_peak\":" << statistics._ring_peak
            << ",\"ring_overflow\":" << statistics._ring_overflow << ",\"m0_performance_comparison\":\"NOT_RUN_D036\"}\n";

        RHI::BindingSetDesc graphics_set;
        for (const auto &binding : layout->ResourceLayout()._bindings)
        {
            if (RHI::HasBindingFlag(binding._flags, RHI::EBindingFlags::kStaticSampler)) continue;
            RHI::BindingValue value;
            value._set = binding._set; value._binding = binding._binding; value._type = binding._type;
            if (binding._type == RHI::EBindingType::kSampler) value._sampler = sampler;
            else value._view = typed_texture;
            graphics_set._bindings.push_back(value);
        }
        check(!RHI::ValidateBindingSet(layout->ResourceLayout(), graphics_set), "BIND-01 actual graphics layout accepts typed texture and sampler set");
        auto typed_graphics = CommandBufferPool::Get("M10 actual typed graphics draw");
        typed_graphics->SetRenderTarget(target.get());
        typed_graphics->DrawFullScreenQuad(material.get());
        typed_graphics->RecordNativeCallback([&](RHICommandBuffer *command)
        {
            auto *native = static_cast<dx::D3DCommandBuffer *>(command);
            native->BindBindingSet(*layout, graphics_set, false);
            native->NativeCmdList()->DrawInstanced(3, 1, 0, 0);
        });
        context.ExecuteCommandBufferSync(typed_graphics);
        CommandBufferPool::Release(typed_graphics);
        context.WaitForGpu();
        check(ReadBindingRaster(target.get(), {.5f, .5f, .5f, 1.f}, directory / "binding-raster-typed.csv"),
              "BIND-03/07 actual typed graphics view replaces legacy material binding with independent GPU pixel oracle");
        ++gpu_cases;

        // The existing DESC-BINDLESS regression supplies the independent old/new GPU payload oracle; this extends it with typed identities.
        dx::GPUVisibleDescriptorAllocator local_allocator;
        local_allocator.EnableValidationStatistics(true);
        D3D12_SHADER_RESOURCE_VIEW_DESC native_srv{};
        native_srv.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        native_srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        native_srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        native_srv.Texture2D.MipLevels = 1;
        const auto index = local_allocator.AllocBindlessSRVIndex();
        rejects([&] { (void)local_allocator.CaptureBindlessHandle(false, index); }, "BIND-06 unpublished native descriptor has no typed publication handle");
        local_allocator.WriteBindlessSRV(index, textures[0]->NativeResource().As<ID3D12Resource>(), native_srv);
        const auto handle = local_allocator.CaptureBindlessHandle(false, index);
        check(handle.IsValid() && local_allocator.ResolveBindlessIndex(handle) == index, "BIND-06 typed publication resolves original stable shader index");
        const auto engine_handle = descriptor_allocator->CaptureBindlessHandle(false, static_cast<u32>(textures[0]->GetBindlessSRVIndex()));
        check(engine_handle._owner != handle._owner, "BIND-06 allocators created across executable and Engine module have unique owner identity");
        rejects([&] { (void)descriptor_allocator->ResolveBindlessIndex(handle); }, "BIND-06 Engine allocator rejects executable allocator publication");
        rejects([&] { (void)local_allocator.ResolveBindlessIndex(engine_handle); }, "BIND-06 executable allocator rejects Engine publication");
        auto wrong_handle = handle;
        ++wrong_handle._owner;
        rejects([&] { (void)local_allocator.ResolveBindlessIndex(wrong_handle); }, "BIND-06 foreign publication owner rejects");
        wrong_handle = handle;
        wrong_handle._type = RHI::EBindingType::kStorageTexture;
        rejects([&] { (void)local_allocator.ResolveBindlessIndex(wrong_handle); }, "BIND-06 SRV publication cannot be rebound as UAV");
        auto held = RHICommandBufferPool::Get("M10 typed publication in-flight owner");
        static_cast<dx::D3DCommandBuffer *>(held.get())->GetDescriptorRecording(local_allocator);
        u32 newer = UINT32_MAX;
        {
            QueueGate gate(device, native_context.GetValidationQueue());
            const auto submitted = context.ExecuteRHICommandBuffers({held.get()});
            check(context.GetFenceValueGPU() < submitted && !gate.Expired(), "BIND-06 typed publication has a real incomplete queue Fence");
            local_allocator.ReleaseBindless(handle);
            rejects([&] { (void)local_allocator.ResolveBindlessIndex(handle); }, "BIND-06 release invalidates borrowed handle immediately");
            newer = local_allocator.AllocBindlessSRVIndex();
            check(newer != index, "BIND-06 released in-flight index is unavailable for reuse");
            local_allocator.WriteBindlessSRV(newer, textures[1]->NativeResource().As<ID3D12Resource>(), native_srv);
            gate.Release();
            context.WaitForFence(submitted);
            check(!gate.Expired(), "BIND-06 actual Fence completed without gate watchdog");
        }
        RHICommandBufferPool::Release(held);
        local_allocator.CollectCompleted();
        const auto reused = local_allocator.AllocBindlessSRVIndex();
        check(reused == index, "BIND-06 retired index is reusable only after its recording Fence");
        local_allocator.WriteBindlessSRV(reused, textures[2]->NativeResource().As<ID3D12Resource>(), native_srv);
        const auto updated_handle = local_allocator.CaptureBindlessHandle(false, reused);
        check(updated_handle._index == handle._index && updated_handle._generation != handle._generation,
              "BIND-06 same shader index receives a distinct publication generation");
        rejects([&] { local_allocator.ReleaseBindless(handle); }, "BIND-06 stale typed release cannot retire the replacement publication");
        check(local_allocator.ResolveBindlessIndex(updated_handle) == reused, "BIND-06 stale release preserves active replacement");
        std::vector<std::future<bool>> concurrent;
        for (unsigned thread = 0; thread < 8; ++thread)
            concurrent.emplace_back(std::async(std::launch::async, [&]
            {
                for (unsigned iteration = 0; iteration < 32; ++iteration)
                {
                    const auto slot = local_allocator.AllocBindlessSRVIndex();
                    local_allocator.WriteBindlessSRV(slot, textures[0]->NativeResource().As<ID3D12Resource>(), native_srv);
                    const auto publication = local_allocator.CaptureBindlessHandle(false, slot);
                    if (local_allocator.ResolveBindlessIndex(publication) != slot) return false;
                    local_allocator.ReleaseBindless(publication);
                }
                return true;
            }));
        for (auto &thread : concurrent) check(thread.get(), "BIND-09 concurrent typed descriptor create publish resolve and release");
        local_allocator.ReleaseBindless(updated_handle);
        local_allocator.ReleaseBindless(local_allocator.CaptureBindlessHandle(false, newer));
        local_allocator.CollectCompleted();
        const auto final_slots = local_allocator.ReadValidationStatistics();
        check(final_slots._srv_active == 0 && final_slots._srv_pending == 0 && final_slots._srv_free == local_allocator.BindlessSRVCapacity(),
              "BIND-09 concurrent typed publications retire to a bounded empty allocator");
        ValidateBindingLargeConstants(directory, output.get(), check, rejects);
        ++gpu_cases;
        ValidateBindingStructConstants(directory, output.get(), check);
        ++gpu_cases;

        std::ofstream(directory / "binding-integration.json") << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"gpu_cases\":" << gpu_cases
            << ",\"draws\":1027,\"concurrent_publications\":256,\"gated_fences\":1,\"coverage\":[\"BIND-01\",\"BIND-02\",\"BIND-03\",\"BIND-04\","
            << "\"BIND-05\",\"BIND-06\",\"BIND-07\",\"BIND-09\",\"BIND-10\"]}\n";
#else
        throw std::runtime_error("Binding integration requires the Debug validation seam");
#endif
    }
}
