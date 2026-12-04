#include "pch.h"
#include "Render/RenderingStates.h"

#include "Framework/Common/Application.h"

#include <mutex>

namespace Ailu::Render
{
    namespace
    {
        CommandRenderingStatesData s_frontend_data;
        std::mutex s_snapshot_mutex;

        void RequireFrontendOwner()
        {
            if (Application::Instance() != nullptr && !Application::IsMainThread())
                throw std::logic_error("Frontend rendering statistics require the application main thread");
        }
    }

    CommandRenderingStatesData &RenderingStates::FrontendData(u64 frame_id)
    {
        RequireFrontendOwner();
        if (frame_id == kInvalidRenderingFrameId)
            throw std::invalid_argument("Invalid frontend statistics frame");
        if (s_frontend_data._frontend_frame_id != kInvalidRenderingFrameId && s_frontend_data._frontend_frame_id != frame_id)
            throw std::logic_error("Frontend rendering statistics must be sealed before advancing frames");
        s_frontend_data._frontend_frame_id = frame_id;
        return s_frontend_data;
    }

    CommandRenderingStatesData RenderingStates::TakeFrontendData(u64 frame_id)
    {
        RequireFrontendOwner();
        if (frame_id == kInvalidRenderingFrameId)
            throw std::invalid_argument("Invalid frontend statistics frame");
        if (s_frontend_data._frontend_frame_id != kInvalidRenderingFrameId && s_frontend_data._frontend_frame_id != frame_id)
            throw std::logic_error("Cannot seal frontend rendering statistics into a different frame");
        const auto data = s_frontend_data;
        s_frontend_data.Reset();
        return data;
    }

    void RenderingStates::DiscardFrontendData()
    {
        RequireFrontendOwner();
        s_frontend_data.Reset();
    }

    void RenderingStates::BeginBackendFrame(u64 frame_id)
    {
        if (frame_id == kInvalidRenderingFrameId)
            throw std::invalid_argument("Invalid backend statistics frame");
        s_render_data._frame_id = frame_id;
    }

    RenderingStatesData RenderingStates::DisplayData()
    {
        std::lock_guard lock(s_snapshot_mutex);
        return s_display_data;
    }

    void RenderingStates::Reset()
    {
        {
            std::lock_guard lock(s_snapshot_mutex);
            s_display_data = s_render_data;
        }
        DiscardBackendData();
    }

    void RenderingStates::DiscardBackendData()
    {
        memset(&s_render_data, 0, offsetof(RenderingStatesData, _flag));
        s_render_data._frame_id = kInvalidRenderingFrameId;
    }
}
