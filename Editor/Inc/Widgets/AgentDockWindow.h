#pragma once
#ifndef __AGENT_DOCK_WINDOW_H__
#define __AGENT_DOCK_WINDOW_H__

#include "Automation/AgentSessionClient.h"
#include "Dock/DockWindow.h"
#include "generated/AgentDockWindow.gen.h"

namespace Ailu
{
    namespace Render
    {
        class Texture2D;
    }

    namespace UI
    {
        class Button;
        class CheckBox;
        class Image;
        class Text;
        class VerticalBox;
    }// namespace UI

    namespace Editor
    {
        // Core-owned Agent UX. The optional AiluAgentPlugin provides bounded JSON
        // session/plan state; this window never receives plugin UI objects.
        ACLASS()
        class AgentDockWindow final : public DockWindow
        {
            GENERATED_BODY()
        public:
            AgentDockWindow();
            void Update(f32 dt) override;

        private:
            void BuildUI();
            void RefreshUi();
            void RebuildSessions();
            void RebuildDetails();
            void RebuildArtifacts();
            void LoadArtifactPreview(StringView path);
            void OnApplyClicked();
            void OnRejectClicked();
            void OnCancelClicked();
            void OnRefreshClicked();

            AgentSessionClient _client;
            u64 _observed_revision = 0u;
            String _observed_session;
            f32 _poll_elapsed = 0.0f;
            String _preview_path;
            Ref<Render::Texture2D> _preview_texture;

            UI::Text *_status = nullptr;
            UI::Text *_approval_hint = nullptr;
            UI::Text *_log_text = nullptr;
            UI::VerticalBox *_session_list = nullptr;
            UI::VerticalBox *_step_list = nullptr;
            UI::VerticalBox *_artifact_list = nullptr;
            UI::CheckBox *_allow_destructive = nullptr;
            UI::Button *_apply_button = nullptr;
            UI::Button *_reject_button = nullptr;
            UI::Button *_cancel_button = nullptr;
            UI::Image *_preview_image = nullptr;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AGENT_DOCK_WINDOW_H__
