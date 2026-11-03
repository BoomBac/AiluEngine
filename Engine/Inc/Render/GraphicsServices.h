#pragma once

#include "Framework/Platform/Api.h"

namespace Ailu { class IGPUTimer; }
namespace Ailu::RHI::DX12 { class D3DContext; }
namespace Ailu::Render
{
    class Shader;
    class ComputeShader;
    class RayTracingShader;

    // Render/tool services, deliberately outside the Device/Queue contract. No new task pool or native lifetime owner.
    class AILU_API GraphicsServices final
    {
    public:
        GraphicsServices(const GraphicsServices &) = delete;
        GraphicsServices &operator=(const GraphicsServices &) = delete;
        void CompileShaderAsync(Shader &shader);
        void CompileShaderAsync(ComputeShader &shader);
        void CompileShaderAsync(RayTracingShader &shader);
        void TakeCapture();
        void TakePixCapture(bool open_ui = true);
        void TakeRenderDocCapture();
        IGPUTimer *Timer() const;

    private:
        friend class RHI::DX12::D3DContext;
        explicit GraphicsServices(RHI::DX12::D3DContext &context) : _context(context) {}
        RHI::DX12::D3DContext &_context;
    };
}
