#pragma once

#include "Framework/Common/Application.h"
#include "Render/FrameResource.h"
#include "Render/GraphicsContext.h"
#include <stdexcept>

namespace Ailu::Tests
{
    // Standalone validation bypasses RenderPipeline. Finish each allocation lease through a real terminal before rotating its storage.
    inline void AdvanceStandaloneFrameForValidation(Render::FrameResourceManager &manager)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        if (&manager != FrameResourceManager::TryGet() || context.HasProducingFrame() || context.HasSubmissionFrameProtocol())
            throw std::logic_error("Standalone validation requires the global manager outside an explicit submission protocol");
        const auto previous = manager.GetActiveFrameTicket();
        if (previous.IsValid())
        {
            const auto state = manager.CaptureSlotState(previous);
            if (state._failed)
                throw std::logic_error("Standalone validation cannot rotate a failed slot");
            if (!state._cpu_complete)
            {
                if (state._sealed)
                {
                    if (!context.IsSubmissionFrameOpen())
                        throw std::logic_error("A queued standalone terminal must be started before advancing validation storage");
                    context.WaitForSubmissionFrame();
                }
                else
                {
                    const bool backend_active = context.IsSubmissionFrameOpen();
                    context.EndFrame();
                    if (auto *app = Application::Instance(); app != nullptr && app->_is_multi_thread_rendering.load())
                    {
                        if (!backend_active)
                            app->NotifyRender();
                        app->WaitForRender();
                    }
                }
                if (!manager.CaptureSlotState(previous)._cpu_complete)
                    throw std::logic_error("Standalone terminal did not publish the prior slot's CPU completion");
            }
        }
        manager.NewFrame(previous.IsValid() ? previous._frame_id + 1u : 0u);
    }
}
