#pragma once

#include "Physics3DDeliveryFixture.h"
#include "Framework/Common/Application.h"
#include <chrono>

namespace Ailu::Tests::Physics3DDelivery
{
    // Explicit opt-in validation mode used by both real applications. It never affects ordinary launches.
    class ApplicationRun
    {
    public:
        ApplicationRun(Application &app, const std::filesystem::path &output) : _app(app), _output(output)
        {
            auto &manager = SceneManagement::SceneMgr::Get();
            Check(manager.ActiveScene() && manager.ActiveScene()->AssetGuid() == Guid(kSceneGuid), "Expected the shared Jolt delivery scene asset");
            manager.EnterPlayMode();
            _runner = std::make_unique<Runner>(*manager.ActiveScene(), output);
            _runner->_on_complete = [&manager] { manager.SetPhysics3DPaused(true); };
            _started = std::chrono::steady_clock::now();
            _begin = app._before_update.Subscribe([this]
            {
                if (std::chrono::steady_clock::now() - _started > std::chrono::seconds(180))
                {
                    std::ofstream(_output / "physics-failure.txt") << "Timeout before 600 fixed steps\n";
                    _app.RequestExit();
                }
            });
            _end = app._after_update.Subscribe([this]
            {
                if (!_runner->Done()) return;
                try
                {
                    _runner->Validate();
                    _passed = true;
                }
                catch (const std::exception &error) { std::ofstream(_output / "physics-failure.txt") << error.what() << '\n'; }
                _app.RequestExit();
            });
        }
        ~ApplicationRun()
        {
            _app._before_update.Unsubscribe(_begin);
            _app._after_update.Unsubscribe(_end);
            _runner.reset();
            SceneManagement::SceneMgr::Get().ExitPlayMode();
        }
        bool Passed() const { return _passed; }
    private:
        Application &_app;
        std::filesystem::path _output;
        std::unique_ptr<Runner> _runner;
        std::chrono::steady_clock::time_point _started;
        Delegate<>::Handle _begin = Delegate<>::kInvalidHandle, _end = Delegate<>::kInvalidHandle;
        bool _passed = false;
    };
}
