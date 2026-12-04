#pragma once
#ifndef __D3D_RAY_TRACING_SCENE_H__
#define __D3D_RAY_TRACING_SCENE_H__
#include <wrl/client.h>
#include "d3dx12.h"
#include "RHI/DX12/D3DResource.h"
#include "RHI/DX12/DescriptorManager.h"
#include "Render/RayTracing/RayTracingScene.h"

namespace Ailu::RHI::DX12
{
    using Render::BindParams;
    using Render::UploadParams;
    using Render::GraphicsContext;
    using Render::RHICommandBuffer;
    using Microsoft::WRL::ComPtr;

    struct D3DRayTracingSceneBuildSnapshot final : Render::RayTracingSceneBuildSnapshot
    {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC _build_desc{};
        D3DResource _scratch_resource;
        D3DResource _tlas_resource;
        D3DResource _instance_descs_resource;
        Vector<ComPtr<ID3D12Resource>> _blas_resources;
    };

    struct D3DRayTracingSceneBindingSnapshot final : Render::RayTracingSceneBindingSnapshot
    {
        ~D3DRayTracingSceneBindingSnapshot() final;
        void Bind(RHICommandBuffer *command, u16 slot) const final;
        D3DResource _tlas_resource;
        GPUVisibleDescriptorAllocation _srv;
    };

    class D3DRayTracingScene : public Render::RayTracingScene
    {
        friend class D3DContext;
    public:
        D3DRayTracingScene();
        ~D3DRayTracingScene();
        D3D12_GPU_VIRTUAL_ADDRESS GetTLASGpuAddress() const { return _tlas_gpu_address; }
        Ref<const Render::RayTracingSceneBuildSnapshot> CaptureBuildSnapshot(bool is_update) final;
        Ref<const Render::RayTracingSceneBindingSnapshot> CaptureBindingSnapshot() final;
    private:
        void UploadImpl(Render::GraphicsContext* ctx,Render::RHICommandBuffer* rhi_cmd,Render::UploadParams* params) final;
        void BindImpl(Render::RHICommandBuffer* rhi_cmd, const Render::BindParams& params) final;
        bool NeedRecreateBuildResource() const final;
    private:
        D3DResource _scratch_resource;
        D3DResource _tlas_resource;
        Ref<const D3DRayTracingSceneBindingSnapshot> _binding_snapshot;
        D3D12_GPU_VIRTUAL_ADDRESS _tlas_gpu_address = 0u;
        u32 _instance_capacity = 0u;
    };
}

#endif // !__D3D_RAY_TRACING_SCENE_H__
