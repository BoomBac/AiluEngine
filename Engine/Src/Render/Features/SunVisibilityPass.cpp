#include "Render/Features/SunVisibilityPass.h"

#include "Framework/Common/ResourceMgr.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "Render/Texture.h"

#include <cmath>

namespace Ailu::Render
{
    namespace
    {
        constexpr u64 kHistoryIdleFrameLimit = 120u;
        const ShaderPropertyId kCameraDepthTexturePropertyId = Shader::PropertyID("_CameraDepthTexture");
        const ShaderPropertyId kSunVisibilityPropertyId = Shader::PropertyID("_SunVisibility");
        const ShaderPropertyId kTanHalfFovYPropertyId = Shader::PropertyID("_tan_half_fov_y");
        const ShaderPropertyId kDepthTexWidthPropertyId = Shader::PropertyID("_depth_tex_width");
        const ShaderPropertyId kDepthTexHeightPropertyId = Shader::PropertyID("_depth_tex_height");

        Ref<RenderTexture> CreateVisibilityTexture(const String &name)
        {
            TextureDesc desc(1u, 1u, ERenderTargetFormat::kRFloat);
            desc._is_color_target = false;
            desc._is_random_access = true;
            desc._is_linear = true;
            desc._fixed_size = true;
            return RenderTexture::Create(desc, name);
        }
    }

    SunVisibilityPass::SunVisibilityPass()
    {
        _shader = ResourceMgr::Get().LoadAssetRef<ComputeShader>("Shaders/hlsl/Compute/sun_visibility.alasset");
        const auto shader_snapshot = _shader.Get();
        if (_shader != nullptr)
            _kernel = shader_snapshot->FindKernel("SunVisibility");
    }

    RenderTexture *SunVisibilityPass::GetOutput(const Camera &camera) const
    {
        const auto state_it = _camera_states.find(camera.RuntimeId());
        if (state_it == _camera_states.end() || !state_it->second._has_rendered)
            return nullptr;
        return state_it->second._sun_visibility.get();
    }

    void SunVisibilityPass::Record(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        const RDG::RGHandle depth = rendering_data._rg_handles._depth_tex;
        _output = {};
        const Camera *camera = rendering_data._view._camera;
        if (!depth.IsValid() || camera == nullptr || _shader == nullptr ||
            _kernel == kInvalidComputeShaderKernelId)
            return;

        const auto depth_request = graph.GetTextureCreateDesc(depth);
        const auto &depth_desc = depth_request._key._resource;
        if (depth_desc._extent._width == 0u || depth_desc._extent._height == 0u)
            return;

        const u64 frame_index = g_pGfxContext != nullptr ? g_pGfxContext->GetFrameCount() : 0u;
        for (auto it = _camera_states.begin(); it != _camera_states.end();)
        {
            const CameraVisibilityState &state = it->second;
            if (state._has_rendered && frame_index > state._last_render_frame &&
                frame_index - state._last_render_frame > kHistoryIdleFrameLimit)
                it = _camera_states.erase(it);
            else
                ++it;
        }

        const u64 camera_id = camera->RuntimeId();
        CameraVisibilityState &state = _camera_states[camera_id];
        if (!state._sun_visibility)
        {
            const String suffix = std::to_string(camera_id);
            state._sun_visibility = CreateVisibilityTexture("SunVisibility_" + suffix);
            state._has_rendered = false;
        }
        if (!state._sun_visibility)
            return;
        const f32 tan_half_fov_y = std::tan(camera->VerticalFov() * Math::kDegToRad * 0.5f);
        const f32 depth_tex_width = static_cast<f32>(depth_desc._extent._width);
        const f32 depth_tex_height = static_cast<f32>(depth_desc._extent._height);
        Ref<RDG::RGHandle> output = MakeRef<RDG::RGHandle>();
        const RDG::RGHandle visibility = graph.Import(state._sun_visibility.get());
        graph.AddPass("SunVisibility", RDG::PassDesc(RDG::EPassType::kCompute),
            [this, depth, visibility, output](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(depth);
                *output = builder.Write(visibility, EResourceUsage::kWriteUAV);
                _output = *output;
            }, [this, depth, output, camera_id, frame_index, tan_half_fov_y, depth_tex_width, depth_tex_height]
               (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &)
            {
                const auto shader_snapshot = _shader.Get();
                shader_snapshot->SetFloat(kTanHalfFovYPropertyId, tan_half_fov_y);
                shader_snapshot->SetFloat(kDepthTexWidthPropertyId, depth_tex_width);
                shader_snapshot->SetFloat(kDepthTexHeightPropertyId, depth_tex_height);
                shader_snapshot->SetTexture(_kernel, kCameraDepthTexturePropertyId, graph.Resolve<Texture>(depth));
                shader_snapshot->SetTexture(_kernel, kSunVisibilityPropertyId, graph.Resolve<Texture>(*output));
                cmd->Dispatch(shader_snapshot.get(), _kernel, 1u, 1u, 1u);
                if (const auto state_it = _camera_states.find(camera_id); state_it != _camera_states.end())
                {
                    state_it->second._last_render_frame = frame_index;
                    state_it->second._has_rendered = true;
                }
            });
    }
}
