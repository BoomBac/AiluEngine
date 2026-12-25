#include "pch.h"

#include "Render/SphericalHarmonicsProjector.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/CommandBuffer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Shader.h"
#include "Render/Texture.h"

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kMaxProjectionSize = 128u;

        u32 GetProjectionSize(const Texture *cubemap)
        {
            return std::min<u32>(cubemap->Width(), kMaxProjectionSize);
        }

        u32 GetGroupCount(u32 projection_size)
        {
            const u32 groups_per_axis = (projection_size + 15u) / 16u;
            return groups_per_axis * groups_per_axis * 6u;
        }
    }

    SphericalHarmonicsProjector::SphericalHarmonicsProjector()
    {
        Initialize();
    }

    SphericalHarmonicsProjector::SphericalHarmonicsProjector(bool exact_solid_angles)
    {
        InitializeImpl(exact_solid_angles);
    }

    void SphericalHarmonicsProjector::Initialize() { InitializeImpl(false); }

    bool SphericalHarmonicsProjector::IsProjectionReady() const
    {
        if (!_initialized) return false;
        const auto s=_shader.Get();
        if (!s) return false;
        const auto ready=[&](ComputeShaderKernelId k) {
            const auto v=s->ActiveVariant(k);
            return s->GetKernelVariantState(k,v)==EShaderVariantState::kReady &&
                   s->GetKernelVariantCompilationState(k,v)==EShaderVariantState::kReady;
        };
        return ready(_project_kernel) && ready(_reduce_kernel);
    }

    void SphericalHarmonicsProjector::InitializeImpl(bool exact_solid_angles)
    {
        if (_initialized)
            return;

        _shader = AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/environment_sh_project.alasset");
        const auto shader_snapshot = _shader.Get();
        _project_kernel = _shader != nullptr ? shader_snapshot->FindKernel(exact_solid_angles ? "SHProjectExact" : "SHProject") : kInvalidComputeShaderKernelId;
        _reduce_kernel = _shader != nullptr ? shader_snapshot->FindKernel(exact_solid_angles ? "SHReduceExact" : "SHReduce") : kInvalidComputeShaderKernelId;
        BufferDesc partial_desc;
        partial_desc._target = EGPUBufferTarget::kStructured;
        partial_desc._element_size = sizeof(Vector4f);
        partial_desc._element_num = kPartialCount;
        _partial = GPUBuffer::CreateSync(partial_desc, "EnvironmentSHPartial");
        BufferDesc output_desc;
        output_desc._target = EGPUBufferTarget::kStructured;
        output_desc._element_size = sizeof(Vector4f);
        output_desc._element_num = SphericalHarmonicsL2::kCoefficientCount;
        _output = GPUBuffer::CreateSync(output_desc, "EnvironmentSH");
        _initialized = _shader != nullptr && _partial != nullptr && _output != nullptr &&
                       _project_kernel != kInvalidComputeShaderKernelId && _reduce_kernel != kInvalidComputeShaderKernelId;
    }

    RDG::RGHandle SphericalHarmonicsProjector::RecordRenderGraph(RDG::RenderGraph &graph, RDG::RGHandle cubemap)
    {
        if (!_initialized || !cubemap.IsValid())
            return {};

        const auto partial_handle = graph.Import(_partial.get());
        const auto output_handle = graph.Import(_output.get());
        RDG::RGHandle projected{};
        graph.AddPass("SphericalHarmonicsProject", RDG::PassDesc{RDG::EPassType::kCompute},
                      [&](RDG::RenderGraphBuilder &builder)
                      {
                          builder.ReadRange(cubemap, EResourceUsage::kReadSRV, 0u, 1u, 0u, 6u);
                          (void)builder.Write(partial_handle, EResourceUsage::kWriteUAV);
                          projected = builder.Write(output_handle, EResourceUsage::kWriteUAV);
                      },
                      [this, cubemap, partial_handle, output_handle](RDG::RenderGraph &render_graph, CommandBuffer *cmd, const RenderPassContext &data)
                      {
                          const auto shader_snapshot = _shader.Get();
                          auto *cubemap_texture = render_graph.Resolve<Texture>(cubemap);
                          auto *partial = render_graph.Resolve<GPUBuffer>(partial_handle);
                          auto *output = render_graph.Resolve<GPUBuffer>(output_handle);
                          if (cubemap_texture == nullptr || partial == nullptr || output == nullptr)
                              return;
                          const u32 projection_size = GetProjectionSize(cubemap_texture);
                          const u32 group_count = GetGroupCount(projection_size);
                          const u32 groups_per_axis = (projection_size + 15u) / 16u;

                          shader_snapshot->SetTexture(_project_kernel, "_Cubemap", cubemap_texture);
                          shader_snapshot->SetBuffer(_project_kernel, "_Partial", partial);
                          shader_snapshot->SetInt("_ProjectionSize", projection_size);
                          cmd->RequireState(partial, EResourceState::kUnorderedAccess);
                          cmd->Dispatch(shader_snapshot.get(), _project_kernel, groups_per_axis, groups_per_axis, 6u);
                          cmd->RequireState(partial, EResourceState::kNonPixelShaderResource);

                          shader_snapshot->SetBuffer(_reduce_kernel, "_Partial", partial);
                          shader_snapshot->SetBuffer(_reduce_kernel, "_Output", output);
                          shader_snapshot->SetInt("_PartialCount", group_count);
                          cmd->RequireState(output, EResourceState::kUnorderedAccess);
                          cmd->Dispatch(shader_snapshot.get(), _reduce_kernel, 1u, 1u, 1u);
                          cmd->RequireState(output, EResourceState::kAllShaderResource);
                      });
        return projected;
    }

    void SphericalHarmonicsProjector::Execute(CommandBuffer *cmd, Texture *cubemap, GPUBuffer *output)
    {
        if (!_initialized || cmd == nullptr || cubemap == nullptr || output == nullptr)
            return;
        const u32 projection_size = GetProjectionSize(cubemap);
        const u32 group_count = GetGroupCount(projection_size);
        const u32 groups_per_axis = (projection_size + 15u) / 16u;
        const auto shader_snapshot = _shader.Get();
        shader_snapshot->SetTexture(_project_kernel, "_Cubemap", cubemap);
        shader_snapshot->SetBuffer(_project_kernel, "_Partial", _partial.get());
        shader_snapshot->SetInt("_ProjectionSize", projection_size);
        cmd->RequireState(_partial.get(), EResourceState::kUnorderedAccess);
        cmd->Dispatch(shader_snapshot.get(), _project_kernel, groups_per_axis, groups_per_axis, 6u);
        cmd->RequireState(_partial.get(), EResourceState::kNonPixelShaderResource);
        shader_snapshot->SetBuffer(_reduce_kernel, "_Partial", _partial.get());
        shader_snapshot->SetBuffer(_reduce_kernel, "_Output", output);
        shader_snapshot->SetInt("_PartialCount", group_count);
        cmd->RequireState(output, EResourceState::kUnorderedAccess);
        cmd->Dispatch(shader_snapshot.get(), _reduce_kernel, 1u, 1u, 1u);
        cmd->RequireState(output, EResourceState::kAllShaderResource);
    }
}
