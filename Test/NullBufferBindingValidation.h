#pragma once

#include "Render/Shader.h"
#include "FrameResourceValidation.h"
#include "RhiBindingRasterValidation.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"

namespace Ailu::Tests
{
    inline void RunNullBufferBindingValidation(const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &frames = FrameResourceManager::Get();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(frames);
        const auto path = directory / "NullBufferBinding.hlsl";
        std::ofstream(path) << "//info begin\n//pass begin::\n//name: NullBuffers\n//vert: FullscreenVSMain\n//pixel: PSMain\n"
            "//Cull: Back\n//ZTest: Always\n//ZWrite: Off\n//pass end::\n//info end\n"
            "#include \"Engine/Res/Shaders/hlsl/fullscreen_quad.hlsli\"\n"
            "StructuredBuffer<float> _Structured : register(t0);\nByteAddressBuffer _Raw : register(t1);\n"
            "Buffer<float> _Float : register(t2);\nBuffer<int> _Sint : register(t3);\nBuffer<uint> _Uint : register(t4);\n"
            "RWStructuredBuffer<uint> _Output : register(u0);\n"
            "float4 PSMain(FullScreenPSInput input):SV_TARGET {"
            "if(input.position.x<1 && input.position.y<1) _Output[0]=_Uint[0]+1;"
            "return float4(_Structured[0]+_Raw.Load(0)+_Float[0]+_Sint[0]+_Uint[0],0,0,1);}\n";
        auto shader = Shader::Create(path.wstring());
        RequirePool(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "Null buffer shader compile");
        const std::array<const char *, 6> names{"_Structured", "_Raw", "_Float", "_Sint", "_Uint", "_Output"};
        std::array<Ref<GPUBuffer>, 6> buffers;
        for (u32 index = 0; index < buffers.size(); ++index)
        {
            BufferDesc desc;
            desc._size = desc._element_size = 4;
            desc._element_num = 1;
            desc._target = index == 0 || index == 5 ? EGPUBufferTarget::kStructured :
                index == 1 ? EGPUBufferTarget::kRaw : EGPUBufferTarget::kNone;
            desc._is_random_write = index == 5;
            desc._format = index == 2 ? EALGFormat::kALGFormatR32_FLOAT : index == 3 ? EALGFormat::kALGFormatR32_SINT :
                EALGFormat::kALGFormatR32_UINT;
            buffers[index] = GPUBuffer::CreateSync(desc, names[index]);
            const std::array<u32, 6> values{0x40000000u, 3u, 0x40a00000u, 7u, 11u, 0u};
            if (index != 5) buffers[index]->SetPersistentData(reinterpret_cast<const u8 *>(&values[index]), 4);
        }
        BufferDesc output_desc;
        output_desc._size = output_desc._element_size = 4;
        output_desc._element_num = 1;
        output_desc._target = EGPUBufferTarget::kStructured;
        auto restored_output = GPUBuffer::CreateSync(output_desc, "Restored real UAV");
        Material material(shader.get(), "Explicit null buffer regression");
        Material unset(shader.get(), "Unset buffer control");
        ShaderGlobalResourceSnapshot globals;
        globals._layout_version = globals._binding_version = 1;
        const auto capture = [&](Material &source)
        {
            return source.CaptureDrawState(0, frames.GetActiveFrameSlot(), 1, *frames.GetActiveFrameAllocator(), globals, nullptr);
        };
        RequirePool(capture(unset)._bindings._entry_count == 0, "Unset buffers must not become implicit null bindings");
        for (u32 index = 0; index < names.size(); ++index) material.SetBuffer(names[index], buffers[index].get());
        const auto real = capture(material);
        RequirePool(real._bindings._entry_count == names.size(), "Real buffer capture count");
        const auto fullscreen = Mesh::s_fullscreen_triangle.lock();
        RequirePool(fullscreen != nullptr, "Null buffer regression requires fullscreen mesh");
        context.CreateResourceSync(fullscreen->GetIndexBuffer().get());
        if (const auto vertex = fullscreen->GetVertexBuffer()) context.CreateResourceSync(vertex.get());
        std::array<Ref<RenderTexture>, 3> targets;
        auto command = CommandBufferPool::Get("Real-null-real buffer binding regression");
        for (u32 draw = 0; draw < targets.size(); ++draw)
        {
            targets[draw] = RenderTexture::Create(4, 4, "Null binding output", ERenderTargetFormat::kRGBAFloat, false, true, true);
            context.CreateResourceSync(targets[draw].get());
            for (u32 index = 0; index < names.size(); ++index)
                material.SetBuffer(names[index], draw == 1 ? nullptr : buffers[index].get());
            if (draw == 2) material.SetBuffer(names[5], restored_output.get());
            if (draw == 1)
            {
                globals._resources.emplace(Shader::PropertyID(names[0]), GlobalResourceBinding{buffers[0].get()});
                ++globals._binding_version;
                const auto empty = capture(material);
                RequirePool(empty._bindings._entry_count == names.size(), "Explicit null buffer entries must survive capture");
                for (u32 entry = 0; entry < empty._bindings._entry_count; ++entry)
                    RequirePool(!empty._bindings._entries[entry]._resource.IsValid() && !empty._bindings._entries[entry]._data_version.IsValid(),
                                "Local null shadows global buffer without retaining an upload version");
                RequirePool(real._bindings._entries[0]._resource.IsValid(), "Earlier real snapshot remains immutable");
            }
            command->SetRenderTarget(targets[draw].get());
            // Reproduce a compute/RG SRV use between two draws with identical cached IA views.
            if (draw != 0)
            {
                command->RequireState(fullscreen->GetIndexBuffer().get(), EResourceState::kAllShaderResource);
                if (const auto vertex = fullscreen->GetVertexBuffer()) command->RequireState(vertex.get(), EResourceState::kAllShaderResource);
            }
            command->DrawFullScreenQuad(&material);
        }
        context.ExecuteCommandBufferSync(command);
        CommandBufferPool::Release(command);
        context.WaitForGpu();
        for (u32 draw = 0; draw < targets.size(); ++draw)
            RequirePool(ReadBindingRaster(targets[draw].get(), {draw == 1 ? 0.f : 28.f, 0, 0, 1},
                        directory / ("null-buffer-pixels-" + std::to_string(draw) + ".csv")), "Real-null-real GPU buffer result");
        u32 result = 0;
        context.ReadBack(buffers[5].get(), reinterpret_cast<u8 *>(&result), sizeof(result));
        RequirePool(result == 12, "Null UAV writes must not modify the previous real UAV");
        context.ReadBack(restored_output.get(), reinterpret_cast<u8 *>(&result), sizeof(result));
        RequirePool(result == 12, "Real UAV remains writable after a null UAV draw");
        std::ofstream(directory / "null-buffer-summary.json") <<
            "{\"snapshot_null\":true,\"unset_control\":true,\"local_null_priority\":true,\"same_list_draws\":3,"
            "\"srv_kinds\":5,\"null_uav\":true,\"geometry_srv_roundtrips\":2,\"raster_channels\":192,\"passed\":true}\n";
    }
}
