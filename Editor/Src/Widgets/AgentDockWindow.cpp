#include "Widgets/AgentDockWindow.h"

#include "Automation/AutomationService.h"
#include "EditorApp.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Interface/ImportSettings.h"
#include "Render/Texture.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Widget.h"

#include <format>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            UI::Text *AddLine(UI::VerticalBox *parent, const String &text)
            {
                UI::Text *line = parent->AddChild<UI::Text>(text);
                line->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                return line;
            }

            void StyleButton(UI::Button *button)
            {
                if (button != nullptr)
                    button->SetStyleId("Editor.ToolbarButton");
            }
        }// namespace

        AgentDockWindow::AgentDockWindow() : DockWindow("Agent", {460.0f, 620.0f})
        {
            EditorApp *editor = EditorApp::GetEditor();
            if (editor != nullptr && editor->GetAutomationService() != nullptr)
                _client.SetRegistry(&editor->GetAutomationService()->Registry());
            BuildUI();
            RefreshUi();
        }

        void AgentDockWindow::BuildUI()
        {
            auto *root = _content_root->AddChild<UI::VerticalBox>();
            root->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);

            {
                auto *header = root->AddChild<UI::HorizontalBox>();
                header->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                        .Size(Vector2f(0.0f, 26.0f));
                _status = header->AddChild<UI::Text>("Agent plugin not loaded");
                _status->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill)
                        .FillRate(1.0f);
                auto *refresh = header->AddChild<UI::Button>("Refresh");
                StyleButton(refresh);
                refresh->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size(Vector2f(68.0f, 24.0f));
                refresh->OnMouseClick() += [this](UI::UIEvent &) { OnRefreshClicked(); };
            }

            {
                auto *sessions_scroll = root->AddChild<UI::ScrollView>();
                sessions_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                        .Size(Vector2f(0.0f, 96.0f));
                _session_list = sessions_scroll->AddChild<UI::VerticalBox>();
                _session_list->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            }

            {
                auto *detail_scroll = root->AddChild<UI::ScrollView>();
                detail_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill)
                        .FillRate(1.0f);
                _step_list = detail_scroll->AddChild<UI::VerticalBox>();
                _step_list->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            }

            {
                auto *approval = root->AddChild<UI::HorizontalBox>();
                approval->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                        .Size(Vector2f(0.0f, 28.0f));
                _allow_destructive = approval->AddChild<UI::CheckBox>();
                _allow_destructive->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                        .Size(Vector2f(24.0f, 24.0f));
                _allow_destructive->SetChecked(false, false);
                _approval_hint = approval->AddChild<UI::Text>("Review the plan before applying.");
                _approval_hint->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill)
                        .FillRate(1.0f);
                _apply_button = approval->AddChild<UI::Button>("Apply");
                StyleButton(_apply_button);
                _apply_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size(Vector2f(60.0f, 24.0f));
                _apply_button->OnMouseClick() += [this](UI::UIEvent &) { OnApplyClicked(); };
                _reject_button = approval->AddChild<UI::Button>("Reject");
                StyleButton(_reject_button);
                _reject_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size(Vector2f(60.0f, 24.0f));
                _reject_button->OnMouseClick() += [this](UI::UIEvent &) { OnRejectClicked(); };
                _cancel_button = approval->AddChild<UI::Button>("Cancel");
                StyleButton(_cancel_button);
                _cancel_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size(Vector2f(60.0f, 24.0f));
                _cancel_button->OnMouseClick() += [this](UI::UIEvent &) { OnCancelClicked(); };
            }

            {
                _preview_image = root->AddChild<UI::Image>();
                _preview_image->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed)
                        .Size(Vector2f(240.0f, 135.0f));
                _preview_image->SetVisible(false);
            }

            {
                auto *artifacts_scroll = root->AddChild<UI::ScrollView>();
                artifacts_scroll->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                        .Size(Vector2f(0.0f, 88.0f));
                _artifact_list = artifacts_scroll->AddChild<UI::VerticalBox>();
                _artifact_list->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            }

            _log_text = AddLine(root, "");
        }

        void AgentDockWindow::Update(f32 dt)
        {
            DockWindow::Update(dt);
            _poll_elapsed += dt;
            if (_poll_elapsed < 0.5f)
                return;
            _poll_elapsed = 0.0f;

            const bool available = _client.PluginAvailable();
            if (available)
                _client.Refresh();
            if (!available || _client.Revision() != _observed_revision ||
                _client.SelectedSessionId() != _observed_session)
            {
                _observed_revision = _client.Revision();
                _observed_session = _client.SelectedSessionId();
                RefreshUi();
            }
        }

        void AgentDockWindow::RefreshUi()
        {
            if (_status == nullptr)
                return;
            const bool available = _client.PluginAvailable();
            _status->SetText(available ? std::format("AiluAgentPlugin loaded (revision {})", _client.Revision())
                                       : "AiluAgentPlugin is not loaded");
            RebuildSessions();
            RebuildDetails();
            RebuildArtifacts();
            _log_text->SetText(_client.LastError().empty() ? String{} : std::format("Last error: {}", _client.LastError()));
        }

        void AgentDockWindow::RebuildSessions()
        {
            if (_session_list == nullptr)
                return;
            _session_list->ClearChildren();
            if (_client.Sessions().empty())
            {
                AddLine(_session_list, "No agent sessions.");
                return;
            }
            for (const AgentSessionView &session : _client.Sessions())
            {
                auto *button = _session_list->AddChild<UI::Button>(
                    std::format("{}  [{}]", session._session_id, session._state));
                StyleButton(button);
                button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed)
                        .Size(Vector2f(0.0f, 24.0f));
                const String session_id = session._session_id;
                button->OnMouseClick() += [this, session_id](UI::UIEvent &)
                {
                    _client.Select(session_id);
                    _observed_session = session_id;
                    RefreshUi();
                };
            }
        }

        void AgentDockWindow::RebuildDetails()
        {
            if (_step_list == nullptr)
                return;
            _step_list->ClearChildren();
            const AgentSessionView *selected = _client.Selected();
            if (selected == nullptr)
            {
                AddLine(_step_list, "No agent session is selected.");
                _apply_button->SetInteractiveEnabled(false);
                _reject_button->SetInteractiveEnabled(false);
                _cancel_button->SetInteractiveEnabled(false);
                _allow_destructive->SetVisible(false);
                return;
            }

            AddLine(_step_list, std::format("Request: {}", selected->_request));
            AddLine(_step_list, std::format("Agent: {}   State: {}", selected->_agent, selected->_state));
            if (!selected->_response.empty())
                AddLine(_step_list, std::format("Response: {}", selected->_response));

            for (size_t index = 0u; index < selected->_steps.size(); ++index)
            {
                const AgentPlanStep &step = selected->_steps[index];
                AddLine(_step_list, std::format("[{}] {} ({}){}", index, step._operation, step._permission,
                                                step._destructive ? "  APPROVAL REQUIRED" : ""));
                if (!step._summary.empty())
                    AddLine(_step_list, "    " + step._summary);
            }

            const bool pending = selected->_state == "needs_approval";
            const bool destructive = _client.HasDestructiveSteps();
            _allow_destructive->SetVisible(destructive);
            _allow_destructive->SetChecked(false, false);
            _approval_hint->SetText(destructive ? "Destructive steps require the checkbox."
                                                : "Review the plan before applying.");
            _apply_button->SetInteractiveEnabled(pending);
            _reject_button->SetInteractiveEnabled(pending);
            _cancel_button->SetInteractiveEnabled(selected->_state == "needs_approval" ||
                                                  selected->_state == "running");
        }

        void AgentDockWindow::RebuildArtifacts()
        {
            if (_artifact_list == nullptr)
                return;
            _artifact_list->ClearChildren();
            const AgentSessionView *selected = _client.Selected();
            if (selected == nullptr)
            {
                _preview_image->SetVisible(false);
                _preview_path.clear();
                _preview_texture.reset();
                return;
            }

            String first_path;
            u32 artifact_count = 0u;
            for (const AgentPlanStep &step : selected->_steps)
            {
                for (size_t index = 0u; index < step._artifact_labels.size(); ++index)
                {
                    AddLine(_artifact_list, step._artifact_labels[index]);
                    ++artifact_count;
                    if (first_path.empty() && index < step._artifact_paths.size())
                        first_path = step._artifact_paths[index];
                }
            }
            if (artifact_count == 0u)
                AddLine(_artifact_list, "No artifacts.");
            LoadArtifactPreview(first_path);
        }

        void AgentDockWindow::LoadArtifactPreview(StringView path)
        {
            if (_preview_image == nullptr)
                return;
            if (path == _preview_path)
            {
                _preview_image->SetVisible(_preview_texture != nullptr);
                return;
            }
            _preview_path = String(path);
            _preview_texture.reset();
            _preview_image->SetVisible(false);
            if (path.empty())
                return;
            TextureImportSetting &settings = TextureImportSetting::Default();
            _preview_texture = AssetSystem::Get().LoadExternalTexture(Path(String(path)), settings);
            if (_preview_texture != nullptr)
            {
                _preview_image->SetTexture(_preview_texture.get());
                _preview_image->SetVisible(true);
            }
        }

        void AgentDockWindow::OnApplyClicked()
        {
            const AutomationResult result = _client.Apply(_allow_destructive->IsChecked());
            if (!result._success)
                _log_text->SetText(std::format("Apply failed: {}", result._error._message));
            else
                _log_text->SetText("Applied the selected agent plan.");
            RefreshUi();
        }

        void AgentDockWindow::OnRejectClicked()
        {
            _client.Reject("Rejected in Agent dock");
            RefreshUi();
        }

        void AgentDockWindow::OnCancelClicked()
        {
            _client.Cancel("Cancelled in Agent dock");
            RefreshUi();
        }

        void AgentDockWindow::OnRefreshClicked()
        {
            _client.Refresh();
            RefreshUi();
        }
    }// namespace Editor
}// namespace Ailu
