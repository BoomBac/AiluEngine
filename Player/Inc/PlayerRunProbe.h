#pragma once

#include "Framework/Common/Path.h"
#include <memory>

namespace Ailu
{
    class PlayerApp;

    // Explicit entry-point-owned diagnostics. It observes the ordinary Player and never changes its render/job configuration.
    class PlayerRunProbe final
    {
    public:
        PlayerRunProbe(PlayerApp &app, String run_id, Path output_directory);
        ~PlayerRunProbe();
        PlayerRunProbe(const PlayerRunProbe &) = delete;
        PlayerRunProbe &operator=(const PlayerRunProbe &) = delete;

        const Path &UserDataRoot() const;
        void BindScriptEvents();
        void Initialized();
        void InitializationFailed(int code, const String &message);
        void LoopExited();
        void Failed(const String &stage, const String &message);
        void Detach();
        void Finalized(bool succeeded);
        bool Passed() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> _impl;
    };
}
