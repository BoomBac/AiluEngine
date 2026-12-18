#include "Render/Shader.h"
#include "Render/RenderingData.h"
#include "Render/Features/SSAO.h"
#include "Framework/Common/Profiler.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/CommandBuffer.h"
#include "Render/Renderer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "pch.h"

namespace Ailu::Render
{
    #pragma region SSAO
    SSAO::SSAO() : RenderFeature("SSAO")
    {
    }

    SSAO::~SSAO()
    {
    }

    bool SSAO::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._path == ERenderPath::kDeferred && view_config._purpose == ERenderPurpose::kCamera;
    }

    void Ailu::Render::SSAO::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                             const ResolvedRenderViewConfig &)
    {
        _pass._is_half_res = _is_half_res;
        _pass._is_cbr = _is_cbr;
        _pass._is_debug_mode = _is_debug_mode;
        _pass._event = _is_debug_mode ? ERenderPassEvent::kAfterPostprocess : ERenderPassEvent::kBeforeDeferedLighting;
        renderer.EnqueuePass(&_pass);
    }
#pragma endregion

    #pragma region SSAOPass
    SSAOPass::SSAOPass() : RenderPass("SSAOPass")
    {
        _ssao_computer = AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/ssao_cs.alasset");
        const auto ssao_computer_snapshot = _ssao_computer.Get();
        _ssao_gen_kernel = ssao_computer_snapshot->FindKernel("SSAOGen");
        _ssao_blur_x_kernel = ssao_computer_snapshot->FindKernel("SSAOBlurX");
        _ssao_blur_y_kernel = ssao_computer_snapshot->FindKernel("SSAOBlurY");
        _ssao_gen = MakeRef<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/ssao.alasset").ResolveMutableSnapshot().get(), "Runtime/SSAOGen");
        const auto blit_shader = AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/blit.alasset").ResolveMutableSnapshot();
        _debug_blit_material = MakeRef<Material>(blit_shader.get(), "Runtime/SSAO Debug");
        _debug_blit_material->SetVector("_DebugSourceParams", Vector4f(1.0f, 0.0f, 0.0f, 0.0f));
        _event = ERenderPassEvent::kBeforeDeferedLighting;
    }
    SSAOPass::~SSAOPass()
    {
    }
    void SSAOPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        Vector4f params;
        if (_is_half_res)
            params = {1.0f, 1.0f, (f32) (rendering_data._view._width >> 1), (f32) (rendering_data._view._height >> 1)};
        else
            params = {1.0f, 1.0f, (f32) (rendering_data._view._width), (f32) (rendering_data._view._height)};
        params.x /= params.z;
        params.y /= params.w;
        u16 w = (u16) params.z, h = (u16) params.w;
        TextureDesc desc(w, h, ERenderTargetFormat::kRFloat);
        desc._is_random_access = true;
        desc._mip_num = 1u;
        auto blur_temp = graph.CreateResource(desc, "AO_BlurTemp");
        graph.AddPass("SSAO Compute", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
            {
                    rendering_data._rg_handles._ao_tex = builder.AllocTexture(desc, "_OcclusionTex");
                    builder.Read(rendering_data._rg_handles._depth_tex);
                    builder.Read(rendering_data._rg_handles._gbuffers[0]);
                    rendering_data._rg_handles._ao_tex = builder.Write(rendering_data._rg_handles._ao_tex,EResourceUsage::kWriteUAV); 
            }, 
            [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
                {
                const auto ssao_computer_snapshot = _ssao_computer.Get();
                Vector4f params;
                    if (_is_half_res)
                        params = {1.0f, 1.0f, (f32) (data._view._width >> 1), (f32) (data._view._height >> 1)};
                    else
                        params = {1.0f, 1.0f, (f32) (data._view._width), (f32) (data._view._height)};
                    params.x /= params.z;
                    params.y /= params.w;
                    u16 w = (u16) params.z, h = (u16) params.w;
                ssao_computer_snapshot->SetVector("_AOScreenParams", params);
                ssao_computer_snapshot->SetVector("_HBAOParams", _ao_params);
                ssao_computer_snapshot->SetFloat("_KernelSize", 2.5f);
                ssao_computer_snapshot->SetFloat("_Space_Sigma", 10.1f);
                ssao_computer_snapshot->SetFloat("_Range_Sigma", 0.31f);
                ssao_computer_snapshot->SetTexture(_ssao_gen_kernel, "_CameraNormalsTexture",
                                           graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                ssao_computer_snapshot->SetTexture(_ssao_gen_kernel, "_CameraDepthTexture",
                                           graph.Resolve<Texture>(data._rg_handles._depth_tex));
                ssao_computer_snapshot->SetTexture(_ssao_gen_kernel, "_AOResult",
                                           graph.Resolve<Texture>(data._rg_handles._ao_tex));
                {
                    const auto ssao_computer_snapshot = _ssao_computer.Get();
                    auto [x,y,z] = ssao_computer_snapshot->CalculateDispatchNum(_ssao_gen_kernel,_is_cbr? w >> 1 : w,_is_cbr? h >> 1 : h,1);
                    cmd->Dispatch(ssao_computer_snapshot.get(), _ssao_gen_kernel, x, y, 1);
                }
            });
        graph.AddPass("SSAO Blur", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
                    {
                        builder.Read(rendering_data._rg_handles._ao_tex);
                        builder.Read(rendering_data._rg_handles._gbuffers[0]);
                        builder.Read(rendering_data._rg_handles._gbuffers[0]);
                        builder.Read(rendering_data._rg_handles._depth_tex);
                        blur_temp = builder.Write(blur_temp, EResourceUsage::kWriteUAV); 
                    }, [params, w, h, this, blur_temp](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
                      { 
                const auto ssao_computer_snapshot = _ssao_computer.Get();
                ssao_computer_snapshot->SetVector("_AOScreenParams", params);
                ssao_computer_snapshot->SetVector("_HBAOParams", _ao_params);
                ssao_computer_snapshot->SetFloat("_KernelSize", 2.5f);
                ssao_computer_snapshot->SetFloat("_Space_Sigma", 10.1f);
                ssao_computer_snapshot->SetFloat("_Range_Sigma", 0.31f);
                {
                    const auto ssao_computer_snapshot = _ssao_computer.Get();
                    auto [x,y,z] = ssao_computer_snapshot->CalculateDispatchNum(_ssao_blur_x_kernel, w, h, 1);
                    ssao_computer_snapshot->SetTexture(_ssao_blur_x_kernel, "_SourceTex",
                                               graph.Resolve<Texture>(data._rg_handles._ao_tex));
                    ssao_computer_snapshot->SetTexture(_ssao_blur_x_kernel, "_CameraNormalsTexture",
                                               graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    ssao_computer_snapshot->SetTexture(_ssao_blur_x_kernel, "_CameraNormalsTexture",
                                               graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    ssao_computer_snapshot->SetTexture(_ssao_blur_x_kernel, "_CameraDepthTexture",
                                               graph.Resolve<Texture>(data._rg_handles._depth_tex));
                    ssao_computer_snapshot->SetTexture(_ssao_blur_x_kernel, "_DenoiseResult",
                                               graph.Resolve<Texture>(blur_temp));
                    cmd->Dispatch(ssao_computer_snapshot.get(), _ssao_blur_x_kernel, x, y, 1);
                }
            });
        graph.AddPass("SSAO Final", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
                      {
                    builder.Read(blur_temp);
                    builder.Read(rendering_data._rg_handles._gbuffers[0]);
                    builder.Read(rendering_data._rg_handles._gbuffers[0]);
                    builder.Read(rendering_data._rg_handles._depth_tex);
                    rendering_data._rg_handles._ao_tex = builder.Write(rendering_data._rg_handles._ao_tex, EResourceUsage::kWriteUAV);
                     }, [params, w, h, this, blur_temp](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
                      { 
                const auto ssao_computer_snapshot = _ssao_computer.Get();
                ssao_computer_snapshot->SetVector("_AOScreenParams", params);
                ssao_computer_snapshot->SetVector("_HBAOParams", _ao_params);
                ssao_computer_snapshot->SetFloat("_KernelSize", 2.5f);
                ssao_computer_snapshot->SetFloat("_Space_Sigma", 10.1f);
                ssao_computer_snapshot->SetFloat("_Range_Sigma", 0.31f);
                {
                    const auto ssao_computer_snapshot = _ssao_computer.Get();
                    auto [x,y,z] = ssao_computer_snapshot->CalculateDispatchNum(_ssao_blur_y_kernel, w, h, 1);
                    ssao_computer_snapshot->SetTexture(_ssao_blur_y_kernel, "_SourceTex", graph.Resolve<Texture>(blur_temp));
                    ssao_computer_snapshot->SetTexture(_ssao_blur_y_kernel, "_CameraNormalsTexture",
                                               graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    ssao_computer_snapshot->SetTexture(_ssao_blur_y_kernel, "_CameraNormalsTexture",
                                               graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    ssao_computer_snapshot->SetTexture(_ssao_blur_y_kernel, "_CameraDepthTexture",
                                               graph.Resolve<Texture>(data._rg_handles._depth_tex));
                    ssao_computer_snapshot->SetTexture(_ssao_blur_y_kernel, "_DenoiseResult",
                                               graph.Resolve<Texture>(data._rg_handles._ao_tex));
                    cmd->Dispatch(ssao_computer_snapshot.get(), _ssao_blur_y_kernel, x, y, 1);
                }
                });
        if (_is_debug_mode)
        {
            graph.AddPass("SSAO Debug", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(rendering_data._rg_handles._ao_tex);
                    rendering_data.FinalColorHandle() = builder.Write(rendering_data.FinalColorHandle(), EResourceUsage::kWriteRTV);
                }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
                { 
                        cmd->Blit(graph.Resolve<Texture>(data._rg_handles._ao_tex), graph.Resolve<RenderTexture>(data.FinalColorHandle()),
                                  _debug_blit_material.get(), 2u);
                });
        }
    }
    #pragma endregion
}// namespace Ailu
