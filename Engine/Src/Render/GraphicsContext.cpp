#include "Render/GraphicsContext.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/GPUResourceManager.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/Texture.h"
#include "Render/FrameResource.h"
#ifdef DEAR_IMGUI
#include "Render/ImGuiRenderer.h"
#include "Ext/imgui/imgui.h"
#endif
#include "pch.h"
#include <Render/CommandBuffer.h>

namespace Ailu::Render
{
	GraphicsContext* g_pGfxContext;
	RenderTexturePool* g_pRenderTexturePool;
	void GraphicsContext::InitGlobalContext()
	{
        TimerBlock b("----------------------------------------------------------- GraphicsContext::InitGlobalContext");
		g_pRenderTexturePool = AL_NEW_TAG(EMemoryTag::kRenderer, RenderTexturePool);//在ctx之前，使得backbuffer可以被注册到池中
		g_pGfxContext = AL_NEW_TAG(EMemoryTag::kRenderer, RHI::DX12::D3DContext);
		g_pGfxContext->Init();
		CommandPool::Init();
        RHI::DX12::GpuResourceManager::Init();
        CommandBufferPool::Init();
        RHICommandBufferPool::Init();
		GraphicsPipelineStateMgr::Init();
        ConstBufferPool::Init();
        FrameResourceManager::Init();
#ifdef DEAR_IMGUI
        if (!Application::Get().IsOffscreen() && ImGui::GetCurrentContext() != nullptr)
            ImGuiRenderer::Init();
#endif
	}
    void GraphicsContext::FinalizeGlobalContext()
    {
        if (g_pGfxContext != nullptr)
        {
            // 先停掉命令 worker 线程（join），之后才允许回收命令 payload，
            // 否则 worker 仍可能在 Alloc/DeAlloc 上访问已释放的池。
            g_pGfxContext->SetMultiThreadRendering(false);
            g_pGfxContext->WaitForGpu();
        }
        CommandBufferPool::ReleaseAll();
#ifdef DEAR_IMGUI
        if (!Application::Get().IsOffscreen())
            ImGuiRenderer::Shutdown();
#endif
        ConstBufferPool::ShutDown();
		GraphicsPipelineStateMgr::Shutdown();
        RHICommandBufferPool::Shutdown();
        CommandBufferPool::Shutdown();
        FrameResourceManager::Shutdown();
                CommandPool::Shutdown();
                AL_DELETE(g_pRenderTexturePool);
                AL_DELETE(g_pGfxContext);
                g_pGfxContext = nullptr;
        RHI::DX12::GpuResourceManager::Shutdown();
        RHI::DX12::D3DContext::ReportLiveObjects();
        }
    GraphicsContext &GraphicsContext::Get()
    {
        return *g_pGfxContext;
    }
}
