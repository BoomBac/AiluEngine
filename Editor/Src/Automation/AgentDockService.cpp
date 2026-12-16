#include "Automation/AgentDockService.h"

#include "Dock/DockManager.h"
#include "Framework/Common/Application.h"
#include "Objects/Type.h"
#include "Widgets/AgentDockWindow.h"

namespace Ailu
{
    namespace Editor
    {
        void AgentDockService::Tick()
        {
            Application *application = Application::Instance();
            if (application == nullptr || application->IsBatchMode() || application->IsCpuOnly())
                return;
            if (_registry == nullptr || !DockManager::IsInitialized())
                return;

            const bool desired = _registry->Find("agent.session.state") != nullptr;
            if (desired && !_last_desired)
                _add_requested = true;
            if (!desired && _last_desired)
                _remove_requested = true;
            _last_desired = desired;

            DockManager &dock_manager = DockManager::Get();
            const String dock_type = AgentDockWindow::StaticType()->FullName();

            if (_dock != nullptr && !_removal_pending && !dock_manager.HasDock(_dock_id))
            {
                // The user closed the panel (or the layout replaced it); keep it
                // closed until the plugin is reloaded.
                _dock = nullptr;
                _dock_id.clear();
            }
            if (_removal_pending && !dock_manager.HasDock(_dock_id))
            {
                _dock = nullptr;
                _dock_id.clear();
                _removal_pending = false;
            }

            // A persisted layout may contain the Agent tab even when the plugin is
            // disabled. Remove that stale core dock instead of showing an empty UX.
            if (!desired && _dock == nullptr && !_removal_pending)
            {
                if (DockWindow *stale = dock_manager.FindDockWindow(dock_type); stale != nullptr)
                {
                    _dock = stale;
                    _dock_id = stale->GetDockPersistenceId();
                    RemoveDock(false);
                }
            }

            if (_add_requested && _dock == nullptr && !_removal_pending)
            {
                if (DockWindow *existing = dock_manager.FindDockWindow(dock_type); existing != nullptr)
                {
                    _dock = existing;
                    _dock_id = existing->GetDockPersistenceId();
                }
                else
                {
                    auto dock = MakeRef<AgentDockWindow>();
                    DockWindow *raw = dock.get();
                    _dock_id = raw->GetDockPersistenceId();
                    dock_manager.AddDock(std::move(dock));
                    dock_manager.OpenInWorkspace(raw);
                    _dock = raw;
                }
                _add_requested = false;
            }

            if (_remove_requested && _dock != nullptr && !_removal_pending)
            {
                RemoveDock(false);
                _remove_requested = false;
            }
        }

        void AgentDockService::RemoveDock(bool synchronous)
        {
            if (_dock == nullptr || !DockManager::IsInitialized())
                return;
            DockManager &dock_manager = DockManager::Get();
            if (synchronous)
            {
                dock_manager.RemoveDock(_dock);
                _dock = nullptr;
                _dock_id.clear();
                _removal_pending = false;
            }
            else
            {
                dock_manager.RequestRemoveDock(_dock);
                _removal_pending = true;
            }
        }

        void AgentDockService::Shutdown()
        {
            RemoveDock(true);
        }
    }// namespace Editor
}// namespace Ailu
