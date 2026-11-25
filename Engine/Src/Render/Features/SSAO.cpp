#include "Render/Features/SSAO.h"
#include "Framework/Common/Profiler.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Framework/Common/ResourceMgr.h"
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
        renderer.EnqueuePass(&_pass);
    }
#pragma endregion

    #pragma region SSAOPass
    SSAOPass::SSAOPass() : RenderPass("SSAOPass")
    {
        _ssao_computer = ResourceMgr::Get().LoadAssetRef<ComputeShader>("Shaders/hlsl/Compute/ssao_cs.alasset");
        _ssao_gen_kernel = _ssao_computer->FindKernel("SSAOGen");
        _ssao_blur_x_kernel = _ssao_computer->FindKernel("SSAOBlurX");
        _ssao_blur_y_kernel = _ssao_computer->FindKernel("SSAOBlurY");
        _ssao_gen = MakeRef<Material>(ResourceMgr::Get().Get<Shader>("Shaders/hlsl/ssao.alasset"), "Runtime/SSAOGen");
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
                Vector4f params;
                    if (_is_half_res)
                        params = {1.0f, 1.0f, (f32) (data._view._width >> 1), (f32) (data._view._height >> 1)};
                    else
                        params = {1.0f, 1.0f, (f32) (data._view._width), (f32) (data._view._height)};
                    params.x /= params.z;
                    params.y /= params.w;
                    u16 w = (u16) params.z, h = (u16) params.w;
                _ssao_computer->SetVector("_AOScreenParams", params);
                _ssao_computer->SetVector("_HBAOParams", _ao_params);
                _ssao_computer->SetFloat("_KernelSize", 2.5f);
                _ssao_computer->SetFloat("_Space_Sigma", 10.1f);
                _ssao_computer->SetFloat("_Range_Sigma", 0.31f);
                _ssao_computer->SetTexture(_ssao_gen_kernel, "_CameraNormalsTexture",
                                           graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                _ssao_computer->SetTexture(_ssao_gen_kernel, "_CameraDepthTexture",
                                           graph.Resolve<Texture>(data._rg_handles._depth_tex));
                _ssao_computer->SetTexture(_ssao_gen_kernel, "_AOResult",
                                           graph.Resolve<Texture>(data._rg_handles._ao_tex));
                {
                    auto [x,y,z] = _ssao_computer->CalculateDispatchNum(_ssao_gen_kernel,_is_cbr? w >> 1 : w,_is_cbr? h >> 1 : h,1);
                    cmd->Dispatch(_ssao_computer.get(), _ssao_gen_kernel, x, y, 1);
                }
            });
        graph.AddPass("SSAO Blur", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
                    {
                        builder.Read(rendering_data._rg_handles._ao_tex);
                        builder.Read(rendering_data._rg_handles._gbuffers[0]);
                        builder.Read(rendering_data._rg_handles._gbuffers[0]);
                        blur_temp = builder.Write(blur_temp, EResourceUsage::kWriteUAV); 
                    }, [params, w, h, this, blur_temp](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
                      { 
                _ssao_computer->SetVector("_AOScreenParams", params);
                _ssao_computer->SetVector("_HBAOParams", _ao_params);
                _ssao_computer->SetFloat("_KernelSize", 2.5f);
                _ssao_computer->SetFloat("_Space_Sigma", 10.1f);
                _ssao_computer->SetFloat("_Range_Sigma", 0.31f);
                {
                    auto [x,y,z] = _ssao_computer->CalculateDispatchNum(_ssao_blur_x_kernel, w, h, 1);
                    _ssao_computer->SetTexture(_ssao_blur_x_kernel, "_SourceTex",
                                               graph.Resolve<Texture>(data._rg_handles._ao_tex));
                    _ssao_computer->SetTexture(_ssao_blur_x_kernel, "_CameraNormalsTexture",
                                               graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    _ssao_computer->SetTexture(_ssao_blur_x_kernel, "_CameraNormalsTexture",
                                               graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    _ssao_computer->SetTexture(_ssao_blur_x_kernel, "_DenoiseResult",
                                               graph.Resolve<Texture>(blur_temp));
                    cmd->Dispatch(_ssao_computer.get(), _ssao_blur_x_kernel, x, y, 1);
                }
            });
        graph.AddPass("SSAO Final", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
                      {
                    builder.Read(blur_temp);
                    builder.Read(rendering_data._rg_handles._gbuffers[0]);
                    builder.Read(rendering_data._rg_handles._gbuffers[0]);
                    rendering_data._rg_handles._ao_tex = builder.Write(rendering_data._rg_handles._ao_tex, EResourceUsage::kWriteUAV);
                     }, [params, w, h, this, blur_temp](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
                      { 
                _ssao_computer->SetVector("_AOScreenParams", params);
                _ssao_computer->SetVector("_HBAOParams", _ao_params);
                _ssao_computer->SetFloat("_KernelSize", 2.5f);
                _ssao_computer->SetFloat("_Space_Sigma", 10.1f);
                _ssao_computer->SetFloat("_Range_Sigma", 0.31f);
                {
                    auto [x,y,z] = _ssao_computer->CalculateDispatchNum(_ssao_blur_y_kernel, w, h, 1);
                    _ssao_computer->SetTexture(_ssao_blur_y_kernel, "_SourceTex", graph.Resolve<Texture>(blur_temp));
                    _ssao_computer->SetTexture(_ssao_blur_y_kernel, "_CameraNormalsTexture",
                                               graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    _ssao_computer->SetTexture(_ssao_blur_y_kernel, "_CameraNormalsTexture",
                                               graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                    _ssao_computer->SetTexture(_ssao_blur_y_kernel, "_DenoiseResult",
                                               graph.Resolve<Texture>(data._rg_handles._ao_tex));
                    cmd->Dispatch(_ssao_computer.get(), _ssao_blur_y_kernel, x, y, 1);
                }
                });
        if (_is_debug_mode)
        {
            graph.AddPass("SSAO Debug", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(rendering_data._rg_handles._ao_tex);
                    rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
                }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
                { 
                        cmd->Blit(graph.Resolve<Texture>(data._rg_handles._ao_tex), graph.Resolve<RenderTexture>(data._rg_handles._color_target));
                });
        }
    }
    #pragma endregion
}// namespace Ailu
