#include "RHI/DX12/D3DContext.h"
#include "Render/Shader.h"
#include "Render/RayTracing/RayTracingShader.h"

namespace Ailu::Render
{
    void GraphicsServices::CompileShaderAsync(Shader &shader) { _context.SubmitShaderUpdate(&shader); }
    void GraphicsServices::CompileShaderAsync(ComputeShader &shader) { _context.SubmitShaderUpdate(&shader); }
    void GraphicsServices::CompileShaderAsync(RayTracingShader &shader) { _context.SubmitShaderUpdate(&shader); }
    void GraphicsServices::TakeCapture() { _context.RequestCaptureImpl(); }
    void GraphicsServices::TakePixCapture(bool open_ui) { _context.RequestPixCaptureImpl(open_ui); }
    void GraphicsServices::TakeRenderDocCapture() { _context.RequestRenderDocCaptureImpl(); }
    IGPUTimer *GraphicsServices::Timer() const { return _context._p_gpu_timer.get(); }
}
namespace Ailu::RHI::DX12
{
    void D3DContext::TakePixCapture(bool open_ui) { _graphics_services.TakePixCapture(open_ui); }
    void D3DContext::TakeRenderDocCapture() { _graphics_services.TakeRenderDocCapture(); }
}
