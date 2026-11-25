#pragma once
#ifndef __SUN_VISIBILITY_PASS_H__
#define __SUN_VISIBILITY_PASS_H__

#include "Assets/AssetRef.h"
#include "Render/CoreType.h"
#include "Render/RenderGraph/RenderGraphFwd.h"
#include "Render/Shader.h"
#include "Render/Texture.h"

#include <unordered_map>

namespace Ailu::Render
{
    class Camera;
    struct RenderPassContext;

    class SunVisibilityPass
    {
    public:
        SunVisibilityPass();

        void Record(RDG::RenderGraph &graph, RenderPassContext &rendering_data);
        RDG::RGHandle GetOutput() const { return _output; }
        RenderTexture *GetOutput(const Camera &camera) const;

    private:
        struct CameraVisibilityState
        {
            Ref<RenderTexture> _sun_visibility;
            u64 _last_render_frame = 0u;
            bool _has_rendered = false;
        };

        AssetRef<ComputeShader> _shader;
        ComputeShaderKernelId _kernel = kInvalidComputeShaderKernelId;
        std::unordered_map<u64, CameraVisibilityState> _camera_states;
        RDG::RGHandle _output;
    };
}

#endif // __SUN_VISIBILITY_PASS_H__
