#include "Render/Features/RTXDI.h"
#include "Objects/Type.h"

#include "Framework/Common/AssetSystem.h"
#include "Render/CommandBuffer.h"
#include "Render/Shader.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"

namespace Ailu::Render
{
    #define GET_MEMBER_NAME(member_name) (std::string_view(#member_name))
    RTXDI::RTXDI() : RenderFeature("RTXDI")
    {
        _rtxdi_compute_shader =
                AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/ray_trace/RTXDI/rtxdi.alasset");
        _rtxdi_pass = MakeScope<RTXDIPass>(_rtxdi_compute_shader);
        const auto rtxdi_compute_shader_snapshot = _rtxdi_compute_shader.Get();
        rtxdi_compute_shader_snapshot->SetInt("_light_sample_count", static_cast<i32>(_light_sample_count));
        rtxdi_compute_shader_snapshot->SetInt("_brdf_sample_count", static_cast<i32>(_brdf_sample_count));
        rtxdi_compute_shader_snapshot->SetBool("_enable_resampling", _enable_resampling);
    }

    bool RTXDI::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._path == ERenderPath::kPathTracing && view_config._purpose == ERenderPurpose::kCamera;
    }

    void RTXDI::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                const ResolvedRenderViewConfig &)
    {
        renderer.EnqueuePass(_rtxdi_pass.get());
    }

    void Ailu::Render::RTXDI::OnPropertyChanged(const PropertyInfo &prop)
    {
        if (prop.Name() == GET_MEMBER_NAME(_light_sample_count) ||
            prop.Name() == GET_MEMBER_NAME(_brdf_sample_count))
        {
            if (_rtxdi_compute_shader)
            {
                const auto rtxdi_compute_shader_snapshot = _rtxdi_compute_shader.Get();
                rtxdi_compute_shader_snapshot->SetInt("_light_sample_count", static_cast<i32>(_light_sample_count));
                rtxdi_compute_shader_snapshot->SetInt("_brdf_sample_count", static_cast<i32>(_brdf_sample_count));
            }
        }
        else if (prop.Name() == GET_MEMBER_NAME(_enable_resampling))
        {
            if (_rtxdi_compute_shader)
            {
                const auto rtxdi_compute_shader_snapshot = _rtxdi_compute_shader.Get();
                rtxdi_compute_shader_snapshot->SetBool("_enable_resampling", _enable_resampling);
            }
        }
    }


    RTXDIPass::RTXDIPass(const AssetRef<ComputeShader> &shader) : _compute_shader(shader), RenderPass("RTXDIPass")
    {
        const auto compute_shader_snapshot = _compute_shader.Get();
        _kernel_ray_gen = _compute_shader ? compute_shader_snapshot->FindKernel("RayGen") : kInvalidComputeShaderKernelId;
        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kAfterTransparent) - 5u);
        _scene_rt_proxy = MakeScope<SceneRayTracingProxy>();

        if (_compute_shader)
        {
            const auto compute_shader_snapshot = _compute_shader.Get();
            compute_shader_snapshot->SetInts("_PickPixel", {0, 0});
            compute_shader_snapshot->SetInt("_debug_hit_box_idx", 0);
            compute_shader_snapshot->SetBool("_show_debug", false);
            compute_shader_snapshot->SetBool("_enable_ris", true);
            compute_shader_snapshot->SetBool("_enable_resampling", true);
            compute_shader_snapshot->SetInt("_prev_surface_buffer_idx", -1);
            compute_shader_snapshot->SetInt("_curr_surface_buffer_idx", -1);
        }
    }

    void RTXDIPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        if (_compute_shader == nullptr || _kernel_ray_gen == kInvalidComputeShaderKernelId)
            return;
        if (!EnsureTarget(rendering_data))
            return;

        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (scene == nullptr || _scene_rt_proxy == nullptr)
            return;

        _scene_rt_proxy->SyncLightCache(scene);
        auto *light_data = _scene_rt_proxy->GetUnifiedLightData();
        if (light_data == nullptr || !light_data->IsReady())
            return;

        _output_handle = graph.Import(_output_texture.get());
        GPUBuffer *prev_reservoir = _use_reservoir_a ? _reservoir_b.get() : _reservoir_a.get();
        GPUBuffer *curr_reservoir = _use_reservoir_a ? _reservoir_a.get() : _reservoir_b.get();

        const auto compute_shader_snapshot = _compute_shader.Get();
        compute_shader_snapshot->SetInt("_curr_reservoir_buffer_handle", _use_reservoir_a ? _reservoir_a->GetBindlessUAVIndex() : _reservoir_b->GetBindlessUAVIndex());
        compute_shader_snapshot->SetInt("_prev_reservoir_buffer_handle", _use_reservoir_a ? _reservoir_b->GetBindlessUAVIndex() : _reservoir_a->GetBindlessUAVIndex());

        graph.AddPass("RTXDI", RDG::PassDesc(RDG::EPassType::kCompute), [&, this](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(rendering_data._rg_handles._gbuffers[0]);
            builder.Read(rendering_data._rg_handles._gbuffers[1]);
            builder.Read(rendering_data._rg_handles._gbuffers[2]);
            builder.Read(rendering_data._rg_handles._gbuffers[3]);
            builder.Read(rendering_data._rg_handles._depth_tex);
            if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
                builder.Read(rendering_data._rg_handles._pre_exposure_ev, EResourceUsage::kReadSRV);
            builder.Read(builder.Import(light_data));
            if (prev_reservoir != nullptr)
                builder.Read(builder.Import(prev_reservoir), EResourceUsage::kWriteUAV);
            if (curr_reservoir != nullptr)
                (void) builder.Write(builder.Import(curr_reservoir), EResourceUsage::kWriteUAV);
            _output_handle = builder.Write(_output_handle, EResourceUsage::kWriteUAV);
        },
        [this, light_data](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
        {
            const auto compute_shader_snapshot = _compute_shader.Get();
            auto *output = graph.Resolve<Texture>(_output_handle);
            if (output == nullptr)
                return;

            const u16 width = static_cast<u16>(data._view._width);
            const u16 height = static_cast<u16>(data._view._height);
            auto [dispatch_x, dispatch_y, dispatch_z] = compute_shader_snapshot->CalculateDispatchNum(_kernel_ray_gen, width, height, 1);

            compute_shader_snapshot->SetTexture(_kernel_ray_gen, "_GBuffer0",
                                        graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
            compute_shader_snapshot->SetTexture(_kernel_ray_gen, "_GBuffer1",
                                        graph.Resolve<Texture>(data._rg_handles._gbuffers[1]));
            compute_shader_snapshot->SetTexture(_kernel_ray_gen, "_GBuffer2",
                                        graph.Resolve<Texture>(data._rg_handles._gbuffers[2]));
            compute_shader_snapshot->SetTexture(_kernel_ray_gen, "_GBuffer3",
                                        graph.Resolve<Texture>(data._rg_handles._gbuffers[3]));
            compute_shader_snapshot->SetTexture(_kernel_ray_gen, "_CameraDepthTexture",
                                        graph.Resolve<Texture>(data._rg_handles._depth_tex));
            compute_shader_snapshot->SetTexture(_kernel_ray_gen, "_GI_Texture", output);
            compute_shader_snapshot->SetBuffer(_kernel_ray_gen, "_UnifiedLights", light_data);
            compute_shader_snapshot->SetInt("_light_count", static_cast<i32>(_scene_rt_proxy->GetUnifiedLightCount()));
            compute_shader_snapshot->SetInts("_GI_TileOffset", {0, 0});
            compute_shader_snapshot->SetInts("_GI_TileSize", {static_cast<i32>(data._view._width), static_cast<i32>(data._view._height)});
            cmd->Dispatch(compute_shader_snapshot.get(), _kernel_ray_gen, dispatch_x, dispatch_y, dispatch_z);
        });

        graph.AddPass("RTXDI Composite", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(_output_handle);
            rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
        },
        [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
        {
            cmd->Blit(_output_handle, data._rg_handles._color_target);
        });

        _use_reservoir_a = !_use_reservoir_a;
    }

    bool RTXDIPass::EnsureTarget(const RenderPassContext &rendering_data)
    {
        if (_output_texture != nullptr &&
            _output_texture->Width() == rendering_data._view._width &&
            _output_texture->Height() == rendering_data._view._height)
        {
            return true;
        }

        TextureDesc desc;
        desc._width = rendering_data._view._width;
        desc._height = rendering_data._view._height;
        desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
        desc._is_random_access = true;
        desc._mip_num = 0;
        _output_texture = Texture2D::Create(desc);
        if (_output_texture == nullptr)
            return false;

        _output_texture->Apply();
        _output_texture->Name("RTXDI_Output");

        BufferDesc buf_desc;
        buf_desc._element_num = rendering_data._view._width * rendering_data._view._height;
        buf_desc._element_size = 24u;//sizeof(Reservoir) restir_di.hlsli
        buf_desc._size = buf_desc._element_num * buf_desc._element_size;
        buf_desc._is_random_write = true;
        buf_desc._format = EALGFormat::kALGFormatUNKOWN;
        buf_desc._target = EGPUBufferTarget::kRaw;
        _reservoir_a = GPUBuffer::Create(buf_desc);
        _reservoir_b = GPUBuffer::Create(buf_desc);
        _reservoir_a->Name("_ReservoirA");
        _reservoir_b->Name("_ReservoirB");

        return true;
    }
}
